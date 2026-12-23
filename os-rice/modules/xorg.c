/* modules/xorg.c -- the X11 session core, the X sibling of modules/wayland.c
 * (i3-sugg §1). POSIX, distro-agnostic: logical names carry Arch's
 * `xorg-*` spelling and pkgmap translates (Void drops the prefix, Debian
 * bundles most of them into x11-xserver-utils/x11-utils).
 *
 * Three things happen here, and skipping any one of them is a classic "i3
 * starts but nothing works" bug:
 *
 *   1. server + client utils + input/video drivers   (a session at all)
 *   2. dbus + elogind                                (polkit, udisks, lid/idle,
 *                                                     portals: all D-Bus)
 *   3. ~/.xprofile as a layered loader (§5)          (env every GUI app
 *                                                     inherits)
 *
 * ~/.xinitrc is seeded once (00-env semantics) so `startx` works without a
 * display manager; a DM user simply never reads it. It is user territory after
 * the first write: os-rice never rewrites it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/cmds.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/service.h"

#include <dirent.h>
#include <fnmatch.h>
#include <stddef.h>

OSR_MODULE("xorg", xorg, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

/* The two root-owned drop-ins this module writes, verbatim. */
static const char *const XINITRC =
    "#!/bin/sh\n"
    "# Seeded once by os-rice (modules/xorg.c) - yours to edit, never rewritten.\n"
    "[ -r \"$HOME/.xprofile\" ] && . \"$HOME/.xprofile\"\n"
    "[ -r /etc/X11/xinit/xinitrc.d ] && for f in /etc/X11/xinit/xinitrc.d/*.sh; do\n"
    "    [ -r \"$f\" ] && . \"$f\"\n"
    "done\n"
    "exec dbus-run-session i3\n";

static const char *const INPUT_CONF =
    "# Seeded once by os-rice (modules/xorg.c).\n"
    "Section \"InputClass\"\n"
    "    Identifier \"system-keyboard\"\n"
    "    MatchIsKeyboard \"on\"\n"
    "    Option \"XkbLayout\" \"us,ru\"\n"
    "    Option \"XkbOptions\" \"grp:alt_shift_toggle,grp_led:scroll\"\n"
    "EndSection\n"
    "\n"
    "Section \"InputClass\"\n"
    "    Identifier \"touchpad\"\n"
    "    MatchIsTouchpad \"on\"\n"
    "    Driver \"libinput\"\n"
    "    Option \"Tapping\" \"on\"\n"
    "    Option \"NaturalScrolling\" \"true\"\n"
    "    Option \"DisableWhileTyping\" \"true\"\n"
    "EndSection\n";

/* The first line of both quirk files, which marks a file as this module's. */
#define QUIRKS_HEADER \
    "# Managed by os-rice (modules/xorg.c) - GPU stability quirks.\n"
#define QUIRKS_FILE  "/20-gpu-quirks.conf"
#define INPUT_FILE   "/30-input.conf"
#define NOUVEAU_FILE "/blacklist-nouveau.conf"

/* Where the kernel log lands, by init: Void's boot copy, socklog's kernel
 * stream, the rotated file of dracut and other distros. */
static const char *const KERNEL_LOGS[] = { "/var/log/dmesg.log",
                                           "/var/log/socklog/kernel/current",
                                           "/var/log/kern.log", NULL };
static const char *const XORG_LOGS[] = { "/var/log/Xorg.0.log",
                                         "/var/log/Xorg.0.log.old", NULL };

/* log_list -- the one log $env names (filled into the caller's two slots),
 * else the fixed guesses: a box that keeps a log elsewhere says so once
 * instead of this list growing. Tests point $env at their fixtures. */
static const char *const *log_list(const char *env, const char *named[2],
                                   const char *const *fixed) {
    named[0] = env_str(env, "");
    named[1] = NULL;
    return named[0][0] != '\0' ? named : fixed;
}

/* log_has -- does path contain needle? A missing file is simply no match. */
static int log_has(const char *path, const char *needle) {
    char *buf;
    size_t len;
    int found;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    found = strstr(buf, needle) != NULL;
    free(buf);
    return found;
}

/* glamor_old_gl -- does the Xorg log say "glamor: Using OpenGL [012]."? The
 * log states the context glamor got, and a pre-GL-3 one is exactly the
 * machine that must not use it. */
static int glamor_old_gl(const char *path) {
    char *buf;
    size_t len;
    const char *p;
    int found = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    p = buf;
    while (!found && (p = strstr(p, "glamor: Using OpenGL ")) != NULL) {
        p += 21;
        if ((*p == '0' || *p == '1' || *p == '2') && p[1] == '.') found = 1;
    }
    free(buf);
    return found;
}

/* xorg_conf_dir -- /etc/X11/xorg.conf.d, or $OSR_XORGCONF_DIR so a test
 * asserts on its own tree. */
static const char *xorg_conf_dir(void) {
    return env_str("OSR_XORGCONF_DIR", "/etc/X11/xorg.conf.d");
}

/* xorg_conf_path -- append xorg_conf_dir() and file to out. */
static void xorg_conf_path(Str *out, const char *file) {
    str_addzz(out, xorg_conf_dir(), file, (const char *)NULL);
}

/* glamor_gpu_hang -- 1 when the kernel log records a GPU hang owned by Xorg:
 *
 *   i915 0000:00:02.0: [drm] GPU HANG: ecode 5:1:020fff7f, in Xorg [6117]
 *
 * glamor renders inside the X server, so a hung render ring owned by Xorg is
 * glamor's (nine in one boot on a gen5 laptop once the option was dropped,
 * each resetting the session). The Xorg log never shows it: the server does
 * not know it hung. */
static int glamor_gpu_hang(void) {
    const char *named[2];
    const char *const *logs = log_list("OSR_KERNEL_LOG", named, KERNEL_LOGS);
    size_t i;

    for (i = 0; logs[i] != NULL; i++) {
        char *buf;
        size_t len;
        const char *at;
        int hit = 0;
        buf = slurp(logs[i], &len);
        if (buf == NULL) continue;
        at = buf;
        while (!hit && (at = strstr(at, "GPU HANG")) != NULL) {
            const char *eol = strchr(at, '\n');
            size_t n = (eol != NULL) ? (size_t)(eol - at) : strlen(at);
            Str line;
            str_init(&line);
            str_add(&line, at, n);
            hit = strstr(str_text(&line), "in Xorg") != NULL;
            str_free(&line);
            at += 8;
        }
        free(buf);
        if (hit) return 1;
    }
    return 0;
}

/* nouveau_conf -- append /etc/modprobe.d/blacklist-nouveau.conf to out, the
 * directory moved by $OSR_MODPROBE_DIR (as OSR_SV_DIR moves /etc/sv in
 * lib/service.c) so a test of what this writes needs no /etc. */
static void nouveau_conf(Str *out) {
    str_addzz(out, env_str("OSR_MODPROBE_DIR", "/etc/modprobe.d"), NOUVEAU_FILE,
              (const char *)NULL);
}

/* nvidia_module_loaded -- 1 when the proprietary nvidia module is loaded
 * (/sys/module/nvidia; $OSR_SYSMOD moves the tree, so a test asks about its
 * fixture and never about the developer's own GPU). */
static int nvidia_module_loaded(void) {
    Str path;
    int loaded;
    str_init(&path);
    str_addzz(&path, env_str("OSR_SYSMOD", "/sys/module"), "/nvidia",
              (const char *)NULL);
    loaded = dir_exists(str_text(&path));
    str_free(&path);
    return loaded;
}

/* nouveau_old_chip -- 1 when the NVIDIA chip is Fermi or older. A local list,
 * not modules/gpu-drivers.c's family table: that maps a codename to the driver
 * branch still supporting it, while this is one line through nouveau's own
 * history (Kepler and newer are maintained, Turing and up run the GSP
 * firmware path). An unknown codename answers 0: it far more often means
 * "newer than this lspci knows", and leaving the driver alone is the safe
 * side. */
static int nouveau_old_chip(void) {
    /* Fermi (GF/NVC), Tesla (G8x/G9x/GT2xx/NV5x), Curie (G7x/NV4x) and the
     * NV3x..NV0x generations behind them. */
    static const char *const old[] = { "GF*",  "NVC*", "G8*",  "G9*",  "GT2*",
                                       "NV5*", "G7*",  "NV4*", "NV3*", "NV2*",
                                       "NV1*", "NV0*", NULL };
    Str chip;
    size_t i;
    int hit = 0;

    str_init(&chip);
    if (!osr_gpu_chip(&chip, "NVIDIA") || chip.len == 0) {
        str_free(&chip);
        return 0;
    }
    for (i = 0; old[i] != NULL && !hit; i++)
        if (fnmatch(old[i], str_text(&chip), 0) == 0) hit = 1;
    if (!hit)
        osr_infof("NVIDIA %s is newer than Fermi - leaving nouveau alone",
                  str_text(&chip));
    str_free(&chip);
    return hit;
}

/* drm_card_of_nouveau -- the N in /sys/class/drm/cardN that nouveau is bound
 * to, or -1. Read from the device's uevent (DRIVER=nouveau), a plain file
 * readable without root or symlinks. $OSR_DRM moves the tree, as it does for
 * lib/detect.c. */
static int drm_card_of_nouveau(void) {
    const char *root = env_str("OSR_DRM", "/sys/class/drm");
    DIR *d = opendir(root);
    struct dirent *ent;
    int card = -1;

    if (!d) return -1;
    while (card < 0 && (ent = readdir(d)) != NULL) {
        Str path;
        const char *n = ent->d_name;
        if (strncmp(n, "card", 4) != 0) continue;
        /* cardN only: cardN-HDMI-A-1 is a connector, not the device. */
        if (strchr(n, '-') != NULL) continue;
        str_init(&path);
        str_addzz(&path, root, "/", n, "/device/uevent", (const char *)NULL);
        if (log_has(str_text(&path), "DRIVER=nouveau")) card = atoi(n + 4);
        str_free(&path);
    }
    closedir(d);
    return card;
}

/* drm_card_of_x -- the N in /dev/dri/cardN the X server opened, or -1. The
 * modesetting driver states it once at startup, the only place the pairing is
 * written down:
 *
 *   (II) modeset(0): using drv /dev/dri/card1
 */
static int drm_card_of_x(void) {
    const char *named[2];
    const char *const *logs = log_list("OSR_XORG_LOG", named, XORG_LOGS);
    size_t i;

    for (i = 0; logs[i] != NULL; i++) {
        char *buf;
        size_t len;
        const char *at;
        buf = slurp(logs[i], &len);
        if (buf == NULL) continue;
        at = strstr(buf, "using drv /dev/dri/card");
        if (at != NULL) {
            int card = atoi(at + 23);
            free(buf);
            return card;
        }
        free(buf);
    }
    return -1;
}

/* x_is_elsewhere -- guard 4: 1 when X runs on a card other than nouveau's,
 * noted in why. Both cards must be known: an unanswerable question vetoes, so
 * a box whose log has rotated away keeps its driver. */
static int x_is_elsewhere(Str *why) {
    int nv = drm_card_of_nouveau();
    int x = drm_card_of_x();

    if (nv < 0) {
        osr_info(
            "nouveau is not bound to any DRM card here - nothing to blacklist");
        return 0;
    }
    if (x < 0) {
        osr_info("cannot tell which DRM card X opened - leaving nouveau alone");
        return 0;
    }
    if (nv == x) {
        osr_infof(
            "X is running on card%d, which nouveau drives - leaving it alone",
            nv);
        return 0;
    }
    str_addz(why, "X runs on another card and ");
    return 1;
}

/* nouveau_evidence -- guard 5: 1 when a kernel log holds one of nouveau's own
 * failure lines, which no other driver prints; the line goes to why. */
static int nouveau_evidence(Str *why) {
    static const char *const signs[] = {
        "failed to create ce channel",
        "failed to evaluate ROM got AE_AML_BUFFER_LIMIT", NULL
    };
    const char *named[2];
    const char *const *logs = log_list("OSR_KERNEL_LOG", named, KERNEL_LOGS);
    size_t i, j;

    for (i = 0; logs[i] != NULL; i++) {
        for (j = 0; signs[j] != NULL; j++) {
            if (log_has(logs[i], signs[j])) {
                str_addzz(why, "the kernel log has \"", signs[j], "\"",
                          (const char *)NULL);
                return 1;
            }
        }
    }
    return 0;
}

/* nouveau_wanted -- 1 when nouveau should be blacklisted, with the reason in
 * why. OSR_BLACKLIST_NOUVEAU (force) 1 or 0 decides alone; otherwise every
 * guard of nouveau_quirk must pass. */
static int nouveau_wanted(const char *force, Str *why) {
    if (strcmp(force, "0") == 0) return 0;
    if (strcmp(force, "1") == 0) {
        str_addz(why, "OSR_BLACKLIST_NOUVEAU=1 was set");
        return 1;
    }
    return env_long("OSR_GPU_COUNT", 1) > 1
           && strstr(env_str("OSR_GPU_VENDOR", ""), "NVIDIA") != NULL
           && !nvidia_module_loaded() && nouveau_old_chip()
           && x_is_elsewhere(why) && nouveau_evidence(why);
}

/* blacklist_nouveau -- write the modprobe.d blacklist and regenerate the
 * initramfs, warning with why, unless the file already holds that text. */
static void blacklist_nouveau(const char *why) {
    Str text, conf;
    char *have;
    size_t hlen;
    int current;

    str_initv(&text, &conf, (Str *)NULL);
    nouveau_conf(&conf);
    str_addz(&text, QUIRKS_HEADER);
    str_addz(
        &text,
        "# The discrete GPU is not driving the panel here (AutoAddGPU off) and\n"
        "# nouveau failed to initialise it - see modules/xorg.c.\n"
        "blacklist nouveau\n"
        "# The blacklist alone is advisory for a modalias autoload; this is what\n"
        "# makes udev and dracut refuse to load it at all.\n"
        "install nouveau /bin/false\n");

    have = slurp(str_text(&conf), &hlen);
    current = have != NULL && hlen == text.len
              && strncmp(have, str_text(&text), hlen) == 0;
    free(have);
    if (current) {
        osr_infof("%s already current, skipping", str_text(&conf));
    } else {
        osr_warnf(
            "blacklisting nouveau: %s (an unused, half-initialised GPU driver "
            "is a hard-lock risk)",
            why);
        (void)osr_write_root(str_text(&conf), str_text(&text));
        /* Without this the module still loads from the initramfs, where the
         * on-disk blacklist has not been read yet. */
        (void)osr_initramfs_regen();
        osr_warn("reboot for the nouveau blacklist to take effect");
    }
    str_freev(&text, &conf, (Str *)NULL);
}

/* unblacklist_nouveau -- remove this module's blacklist only when something
 * positively says so: the operator (force "0"), the proprietary driver took
 * over, or no NVIDIA GPU is left. "The guards said no" is not enough: a
 * working blacklist silences guards 4 and 5, so removing on that would undo
 * itself every run. A file without QUIRKS_HEADER is the user's. */
static void unblacklist_nouveau(const char *force) {
    char *argv[4];
    Str conf;

    if (strcmp(force, "0") != 0 && !nvidia_module_loaded()
        && strstr(env_str("OSR_GPU_VENDOR", ""), "NVIDIA") != NULL)
        return;
    str_init(&conf);
    nouveau_conf(&conf);
    if (file_exists(str_text(&conf))
        && log_has(str_text(&conf), QUIRKS_HEADER)) {
        osr_infof("nouveau no longer needs blacklisting - removing %s",
                  str_text(&conf));
        argv[0] = (char *)"rm";
        argv[1] = (char *)"-f";
        argv[2] = conf.p;
        argv[3] = NULL;
        (void)osr_run_root(argv);
        (void)osr_initramfs_regen();
    }
    str_free(&conf);
}

/* nouveau_quirk -- blacklist nouveau on the one machine shape where it is a
 * liability, and lift a blacklist that is positively no longer wanted. The
 * same class of problem as gpu_quirks, but a kernel module, so it goes in
 * /etc/modprobe.d and the initramfs.
 *
 * The case, a 2010 Optimus laptop: nouveau binds the discrete GF108, fails to
 * initialise it
 *
 *   nouveau 0000:01:00.0: drm: failed to create ce channel, -22
 *   failed to evaluate ROM got AE_AML_BUFFER_LIMIT
 *
 * and then drives nothing, as the panel hangs off the Intel iGPU and
 * AutoAddGPU is off. Such a driver is the piece most likely to lock the box.
 * A working nouveau is somebody's driver, so five guards must ALL pass:
 *
 *   1. More than one GPU: never the only display driver on a box.
 *   2. The NVIDIA chip is Fermi or older (nouveau_old_chip).
 *   3. The proprietary nvidia module is not loaded (then
 *      modules/gpu-drivers.c owns that machine).
 *   4. X is not running on the nouveau card (x_is_elsewhere).
 *   5. nouveau's failure is in the kernel log (nouveau_evidence).
 *
 * Connector state is not a guard: on that laptop nouveau's load detection
 * reported card0-VGA-1 connected, with modes, and nothing plugged in; which
 * card X opened is a fact. OSR_BLACKLIST_NOUVEAU=1 forces it, =0 forbids it.
 *
 * The cost where it fires: with no driver bound, nothing runs the Optimus
 * power-down DSM, so the dGPU may stay powered. */
static void nouveau_quirk(void) {
    const char *force = env_str("OSR_BLACKLIST_NOUVEAU", "");
    Str why;

    str_init(&why);
    if (nouveau_wanted(force, &why))
        blacklist_nouveau(str_text(&why));
    else
        unblacklist_nouveau(force);
    str_free(&why);
}

/* install_session_core -- the server, its utils and drivers, then D-Bus and a
 * seat/login manager. */
static int install_session_core(void) {
    /* Over 40 lines: the package list is one name per line. */
    static const char *const pkgs[] = { "xorg-server",
                                        "xorg-xinit",
                                        "xorg-xauth",
                                        "xorg-xrandr",
                                        "xorg-xset",
                                        "xorg-xsetroot",
                                        "xorg-xprop",
                                        "xorg-xev",
                                        "xorg-xkill",
                                        "xorg-xdpyinfo",
                                        "xorg-xinput",
                                        "xdotool",
                                        "xkeyboard-config",
                                        "setxkbmap",
                                        "xf86-input-libinput",
                                        "mesa-dri",
                                        "xorg-fonts-misc",
                                        "fontconfig",
                                        "dbus",
                                        "dbus-x11",
                                        "polkit",
                                        "libnotify",
                                        NULL };
    static const char *const elogind[] = { "elogind", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing X server + session core", pkgs);

    /* D-Bus and a seat/login manager must be up before any graphical session:
     * without them polkit has no authority to talk to, udisks never
     * auto-mounts, and xss-lock gets no suspend/lid signal to hook (§8). */
    if (!osr_service_enable("dbus"))
        osr_warn("could not enable dbus (needs a real init)");

    /* elogind is systemd-logind carved out for the inits that have no systemd.
     * On a systemd host it is not merely redundant: apt resolves `elogind` by
     * REMOVING systemd-sysv (they both own /run/systemd/seats and Provides:
     * logind), which takes the running init with it. So the package is chosen
     * by init, not by distro. */
    if (strcmp(osr_mod_init(), "systemd") == 0) {
        osr_info("systemd provides logind - skipping elogind");
    } else {
        ok = osr_pkg_install_step("Installing elogind (seat/login manager)",
                                  elogind)
             && ok;
        if (!osr_service_enable("elogind"))
            osr_warn("could not enable elogind (needs a real init)");
    }
    return ok;
}

/* install_xprofile -- ~/.xprofile: loader block + layered drop-ins (§5). */
static int install_xprofile(void) {
    Str dir, dst;
    int ok;

    str_initv(&dir, &dst, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/xprofile.d", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir));
    str_addzz(&dst, osr_mod_home(), "/.xprofile", (const char *)NULL);
    ok = osr_install_xprofile_loader(str_text(&dir), str_text(&dst)) && ok;

    /* 10-session.sh: dotfiles-owned, rice-independent (toolkit workarounds,
     * XDG ids). */
    ok = osr_install_dotfile("xprofile/10-session.sh",
                             ".config/xprofile.d/10-session.sh")
         && ok;
    /* 90-theme.sh: rice-owned, swapped on rice switch (§6). */
    str_setz(&dst, str_text(&dir), "/90-theme.sh", (const char *)NULL);
    (void)osr_install_theme_layer("xprofile", "90-theme.sh", str_text(&dst));
    /* 00-env / 99-local: the user's, never overwritten. */
    str_setz(&dst, str_text(&dir), "/00-env.sh", (const char *)NULL);
    ok = osr_seed_empty(str_text(&dst)) && ok;
    str_setz(&dst, str_text(&dir), "/99-local.sh", (const char *)NULL);
    ok = osr_seed_empty(str_text(&dst)) && ok;

    str_freev(&dir, &dst, (Str *)NULL);
    return ok;
}

/* seed_xinitrc -- ~/.xinitrc, so `startx` works without a display manager. */
static int seed_xinitrc(void) {
    Str dst;
    int ok = 1;

    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.xinitrc", (const char *)NULL);
    if (!file_exists(str_text(&dst))) {
        osr_info("seeding ~/.xinitrc (startx entry point)");
        ok = osr_write_user(str_text(&dst), XINITRC);
        (void)osr_chmod("+x", dst.p, 0);
    }
    str_free(&dst);
    return ok;
}

/* glamor_reason -- append to why the reason glamor must stay off on this box;
 * why stays empty when nothing says so. quirks is the quirks file.
 *
 * Gated on evidence, not on a table of PCI IDs, and on several signatures
 * plus a manual override, because the logs rotate. Naming the one that
 * matched tells a run that did nothing from one that found nothing. */
static void glamor_reason(Str *why, const char *quirks) {
    if (strcmp(env_str("OSR_X_DISABLE_GLAMOR", ""), "1") == 0) {
        str_addz(why, "OSR_X_DISABLE_GLAMOR=1 was set");
    } else if (strcmp(env_str("OSR_X_DISABLE_GLAMOR", ""), "0") == 0) {
        /* The one way to get the option back off: asking for it. */
        osr_info("OSR_X_DISABLE_GLAMOR=0 - leaving X 2D acceleration on");
    } else if (log_has(quirks, "AccelMethod")) {
        /* Sticky: with accel off glamor never loads, so the checks below go
         * quiet because the fix works. Dropping the quirk on that brought
         * the crash back on every window map; it stays until asked off. */
        str_addz(why, "it is already disabled on this machine (glamor cannot "
                      "log evidence for its own absence)");
    } else if (glamor_gpu_hang()) {
        str_addz(why, "the kernel logged a GPU hang owned by Xorg");
    } else if (glamor_old_gl("/var/log/Xorg.0.log")
               || glamor_old_gl("/var/log/Xorg.0.log.old")) {
        str_addz(why, "glamor reported a pre-GL-3 context in the Xorg log");
    } else if (log_has("/var/log/Xorg.0.log.old", "libglamoregl")
               || log_has("/var/log/Xorg.0.log", "libglamoregl")) {
        /* A recorded backtrace through glamor IS the crash this option
         * prevents. */
        str_addz(why, "a previous X crash has glamor in its backtrace");
    } else if (log_has("/var/log/Xorg.0.log.old", "Caught signal 6")) {
        str_addz(why, "the X server aborted (signal 6) in a previous session");
    }
}

/* install_quirks -- write body under QUIRKS_HEADER to path as root, unless
 * the file already holds it (trailing newlines aside). */
static void install_quirks(const char *path, const char *body) {
    Str want;
    char *have;
    size_t hlen;
    int current = 0;

    str_init(&want);
    str_addzz(&want, QUIRKS_HEADER, body, (const char *)NULL);
    have = slurp(path, &hlen);
    if (have != NULL) {
        /* Trailing newlines do not count on either side. */
        size_t wlen = want.len;
        while (hlen > 0 && have[hlen - 1] == '\n') hlen--;
        while (wlen > 0 && str_text(&want)[wlen - 1] == '\n') wlen--;
        current = hlen == wlen && strncmp(have, str_text(&want), wlen) == 0;
        free(have);
    }
    if (current) {
        osr_infof("%s already current, skipping", path);
    } else {
        osr_infof("installing %s", path);
        (void)osr_mkdir_p_root(xorg_conf_dir());
        (void)osr_write_root(path, str_text(&want));
        osr_warnf("X must be restarted (log out) for %s to take effect", path);
    }
    str_free(&want);
}

/* gpu_quirks -- write, or remove when nothing needs it, the root-owned
 * xorg.conf.d quirks file against two crashes that take the whole X server
 * down on old laptops:
 *
 * 1. glamor on a pre-GL-3 GPU. modesetting accelerates 2D through glamor,
 *    which is OpenGL, and on gen4/gen5 Intel Mesa offers only GL 2.1 and
 *    aborts in gallium; glamor runs inside the server, so that is an X
 *    crash. Accel off costs software 2D only: client GL still uses DRI3.
 * 2. A second GPU screen on a hybrid laptop: Xorg auto-adds the discrete GPU
 *    and starts a second glamor stack on a GPU that drives no panel. */
static void gpu_quirks(void) {
    /* Over 40 lines: both quirks feed the one file, written or removed here. */
    Str body, why, quirks;

    str_initv(&body, &why, &quirks, (Str *)NULL);
    xorg_conf_path(&quirks, QUIRKS_FILE);
    glamor_reason(&why, str_text(&quirks));

    if (why.len > 0) {
        osr_warnf(
            "disabling X 2D acceleration: %s (glamor aborts the whole server here)",
            str_text(&why));
        /* A Device section: an OutputClass forwards a few fixed keys and drops
         * AccelMethod. With no BusID it matches the first device claimed, the
         * only one with AutoAddGPU off. */
        str_addz(&body, "Section \"Device\"\n"
                        "    Identifier \"osr-gpu0\"\n"
                        "    Driver \"modesetting\"\n"
                        "    Option \"AccelMethod\" \"none\"\n"
                        "EndSection\n\n");
    }
    if (env_long("OSR_GPU_COUNT", 1) > 1) {
        osr_infof(
            "hybrid graphics (%s GPUs) - not auto-adding the discrete GPU as a second X screen",
            env_str("OSR_GPU_COUNT", "1"));
        str_addz(&body, "Section \"ServerFlags\"\n"
                        "    Option \"AutoAddGPU\" \"off\"\n"
                        "EndSection\n\n");
    }

    if (body.len > 0) {
        install_quirks(str_text(&quirks), str_text(&body));
    } else if (file_exists(str_text(&quirks))) {
        char *argv[4];
        osr_infof("no GPU quirks needed on this machine - removing %s",
                  str_text(&quirks));
        argv[0] = (char *)"rm";
        argv[1] = (char *)"-f";
        argv[2] = quirks.p;
        argv[3] = NULL;
        (void)osr_run_root(argv);
    }
    str_freev(&body, &why, &quirks, (Str *)NULL);
}

/* seed_input_conf -- us,ru with alt+shift toggle, plus tap-to-click and
 * natural scroll on touchpads. Root-owned, written only if absent: a
 * machine's input config is machine territory. */
static void seed_input_conf(void) {
    Str dst;

    str_init(&dst);
    xorg_conf_path(&dst, INPUT_FILE);
    if (!file_exists(str_text(&dst))) {
        osr_infof("installing %s", str_text(&dst));
        (void)osr_mkdir_p_root(xorg_conf_dir());
        (void)osr_write_root(str_text(&dst), INPUT_CONF);
    }
    str_free(&dst);
}

int osrm_xorg(void) {
    int ok;

    ok = install_session_core();
    ok = install_xprofile() && ok;
    ok = seed_xinitrc() && ok;

    gpu_quirks();
    nouveau_quirk();

    seed_input_conf();
    return ok;
}
