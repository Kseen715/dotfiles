/* modules/lightdm.c -- LightDM display manager + GTK greeter (i3-sugg §1.4).
 * The lighter alternative to modules/sddm.c for an X11 rice: no Qt, one config
 * file, and it runs the PAM stack that unlocks the keyring at login (which
 * `startx` does not).
 *
 * The greeter theme is rice-owned but lives in /etc (root), not ~/.config --
 * the greeter runs as its own user before yours exists, so it cannot read your
 * home. That is why this is the one theme layer written as root.
 *
 * Three things are installed here and the last two are what make the boot look
 * like a boot into a desktop rather than a boot into a console:
 *
 *   1. lightdm + lightdm-gtk-greeter                (a display manager at all)
 *   2. /etc/lightdm/lightdm.conf.d/10-osr.conf      (WHICH vt, WHICH session)
 *   3. the greeter theme: conf + user CSS           (§6b, palette-driven)
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"
#include "../lib/service.h"

#include <glob.h>
#include <stddef.h>
#include <unistd.h>

/* The systemd drop-in, verbatim. */
static const char *const VT1_DROPIN =
    "# Written by os-rice (modules/lightdm.c): the greeter is on vt1, so the getty\n"
    "# that would otherwise print `login:` over it must give way.\n"
    "[Unit]\n"
    "Conflicts=getty@tty1.service\n"
    "After=getty@tty1.service\n";

/* conf_has_owned_key -- 1 when path sets minimum-vt, greeter-session or
 * user-session (a `key =` line, leading blanks allowed). */
static int conf_has_owned_key(const char *path) {
    static const char *const keys[] = { "minimum-vt", "greeter-session",
                                        "user-session", NULL };
    char *buf;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        size_t i = 0, k;
        while (i < line.len && is_space(line.start[i])) i++;
        for (k = 0; keys[k] != NULL && !found; k++) {
            size_t n = strlen(keys[k]);
            size_t j = i + n;
            if (line.len - i < n || strncmp(line.start + i, keys[k], n) != 0)
                continue;
            while (j < line.len && is_space(line.start[j])) j++;
            if (j < line.len && line.start[j] == '=') found = 1;
        }
    }
    free(buf);
    return found;
}

/* pick_session -- which session the greeter logs you into. Left unset, lightdm
 * picks whatever .desktop sorts first in /usr/share/xsessions and that is
 * rarely the rice's WM. Prefer i3, fall back to the first entry that actually
 * exists rather than naming a session this machine cannot start. */
static void pick_session(Str *out) {
    static const char *const want[] = { "i3", "i3-with-shmlog", "openbox",
                                        "xfce", NULL };
    glob_t g;
    size_t i;

    for (i = 0; want[i] != NULL; i++) {
        Str p;
        int here;
        str_init(&p);
        str_addzz(&p, "/usr/share/xsessions/", want[i], ".desktop",
                  (const char *)NULL);
        here = file_exists(str_text(&p));
        str_free(&p);
        if (here) {
            str_addz(out, want[i]);
            return;
        }
    }
    if (glob("/usr/share/xsessions/*.desktop", 0, NULL, &g) == 0) {
        for (i = 0; i < g.gl_pathc; i++) {
            Str base;
            if (!file_exists(g.gl_pathv[i])) continue;
            str_init(&base);
            base_of(&base, g.gl_pathv[i]);
            if (base.len > 8)
                str_add(out, str_text(&base), base.len - 8); /* drop .desktop */
            str_free(&base);
            break;
        }
    }
    globfree(&g);
}

/* substitute -- path's text with every {{WALLPAPER_PATH}} replaced by value. */
static void substitute(Str *out, const char *path, const char *value) {
    char *buf;
    size_t len, i;

    buf = slurp(path, &len);
    if (buf == NULL) return;
    for (i = 0; i < len; i++) {
        if (len - i >= 18 && strncmp(buf + i, "{{WALLPAPER_PATH}}", 18) == 0) {
            str_addz(out, value);
            i += 17;
            continue;
        }
        str_addc(out, buf[i]);
    }
    free(buf);
}

/* greeter_home -- the lightdm account's home from `getent passwd lightdm`,
 * /var/lib/lightdm when the account is not there to ask. */
static void greeter_home(Str *out) {
    Str line;
    char *argv[4];

    str_init(&line);
    argv[0] = (char *)"getent";
    argv[1] = (char *)"passwd";
    argv[2] = (char *)"lightdm";
    argv[3] = NULL;
    if (osr_run_capture(argv, &line)) {
        const char *p = str_text(&line);
        int field = 1;
        while (*p != '\0' && *p != '\n' && field < 6) {
            if (*p++ == ':') field++;
        }
        while (*p != '\0' && *p != '\n' && *p != ':') str_addc(out, *p++);
    }
    str_free(&line);
    if (out->len == 0) str_addz(out, "/var/lib/lightdm");
}

/* write_vt_conf -- the boot handoff: greeter on vt1, not behind a login
 * prompt. LightDM's built-in minimum-vt is 7, so on every init that starts a
 * getty on tty1 the console wins the race: you get `login:` on tty1 and the
 * greeter appears on tty7 seconds later. That is the "booted to CLI, then
 * LightDM opened" symptom, and it is a vt choice, not a slow service.
 *
 * conf.d is read BEFORE /etc/lightdm/lightdm.conf, so a distro that spells
 * minimum-vt out in that file would still win -- those keys are commented out
 * (with a marker, and a .bak kept) rather than fought with. */
static void write_vt_conf(void) {
    Str session, conf;
    char *argv[6];

    str_initv(&session, &conf, (Str *)NULL);
    pick_session(&session);
    osr_info("pointing LightDM at vt1 (greeter instead of a console login)");
    (void)osr_mkdir_p_root("/etc/lightdm/lightdm.conf.d");
    str_addz(
        &conf,
        "# Written by os-rice (modules/lightdm.c). Edit lightdm.conf instead:\n"
        "# it is read after this directory and overrides everything here.\n"
        "[LightDM]\n"
        "minimum-vt=1\n"
        "\n"
        "[Seat:*]\n"
        "greeter-session=lightdm-gtk-greeter\n");
    if (session.len > 0) {
        str_addzz(&conf, "user-session=", str_text(&session), "\n",
                  (const char *)NULL);
    }
    (void)osr_write_root("/etc/lightdm/lightdm.conf.d/10-osr.conf",
                         str_text(&conf));
    str_freev(&session, &conf, (Str *)NULL);

    if (!file_exists("/etc/lightdm/lightdm.conf")
        || !conf_has_owned_key("/etc/lightdm/lightdm.conf"))
        return;
    (void)osr_backup_once("/etc/lightdm/lightdm.conf", 1);
    osr_info("commenting out minimum-vt/greeter-session/user-session in "
             "lightdm.conf (10-osr.conf owns them)");
    argv[0] = (char *)"sed";
    argv[1] = (char *)"-i";
    argv[2] = (char *)"-E";
    argv[3] = (char *)"s/^[[:space:]]*(minimum-vt|greeter-session|user-session)"
                      "[[:space:]]*=/#osr# &/";
    argv[4] = (char *)"/etc/lightdm/lightdm.conf";
    argv[5] = NULL;
    (void)osr_run_root(argv);
}

/* systemd_vt1 -- Debian's lightdm.service already conflicts with getty@tty1;
 * a drop-in makes that true on any host and is a no-op where it is already
 * set. */
static void systemd_vt1(void) {
    Str target;
    char *argv[4];

    osr_info("adding lightdm.service drop-in (conflicts with getty@tty1)");
    (void)osr_mkdir_p_root("/etc/systemd/system/lightdm.service.d");
    (void)osr_write_root(
        "/etc/systemd/system/lightdm.service.d/10-osr-vt1.conf", VT1_DROPIN);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"daemon-reload";
    argv[2] = NULL;
    (void)osr_run_root_quiet(argv);

    /* Enabled but never reached is the other half of this bug: with
     * multi-user.target as the default, nothing ever pulls in the DM. */
    str_init(&target);
    argv[1] = (char *)"get-default";
    (void)osr_run_capture(argv, &target);
    str_trim_trailing(&target, '\n');
    if (strcmp(str_text(&target), "graphical.target") != 0) {
        osr_info("setting the default systemd target to graphical.target");
        argv[1] = (char *)"set-default";
        argv[2] = (char *)"graphical.target";
        argv[3] = NULL;
        if (osr_run_root_quiet(argv) != 0)
            osr_warn("could not set graphical.target as default");
    }
    str_free(&target);
}

/* free_vt1 -- nothing else may hold vt1, or the greeter and a getty repaint
 * over each other. */
static void free_vt1(void) {
    if (strcmp(osr_mod_init(), "runit") == 0) {
        /* Void enables agetty-tty1 by default. tty2..tty6 stay, so a greeter
         * that fails to start still leaves a way in. */
        Str link;
        str_init(&link);
        str_addzz(&link, env_str("OSR_SERVICE_DIR", "/var/service"),
                  "/agetty-tty1", (const char *)NULL);
        if (file_exists(str_text(&link)) || dir_exists(str_text(&link))) {
            osr_info(
                "disabling agetty-tty1 (LightDM owns vt1; tty2-tty6 unchanged)");
            (void)osr_service_disable("agetty-tty1");
        }
        str_free(&link);
    } else if (strcmp(osr_mod_init(), "systemd") == 0) {
        systemd_vt1();
    } else if (strcmp(osr_mod_init(), "sysvinit") == 0) {
        /* tty1's getty is an /etc/inittab line here, and rewriting inittab is
         * machine territory. LightDM starting after it is cosmetic, not
         * broken. */
        osr_warn(
            "sysvinit: tty1's getty is set in /etc/inittab - comment its line "
            "out by hand if the console login still flashes before the greeter");
    }
}

/* greeter_background -- install the wallpaper for the user (§6, what the
 * session uses), then place a world-readable copy for the greeter and leave
 * its path in wp. Not tidiness: the greeter runs as `lightdm`, and a home
 * directory is 0700 on Void, Debian and most others, so `lightdm` cannot even
 * traverse into ~/Pictures, let alone read the image. GTK does not report
 * that: it draws the fallback grey and says nothing, which reads as "the theme
 * is broken" rather than "one file is unreadable". */
static void greeter_background(Str *wp) {
    Str base, sys;

    osr_install_wallpaper(wp);
    if (wp->len == 0 || !file_exists(str_text(wp))) {
        osr_warn(
            "this theme ships no wallpaper - the greeter keeps its plain background");
        return;
    }
    str_initv(&base, &sys, (Str *)NULL);
    base_of(&base, str_text(wp));
    str_addzz(&sys, "/usr/share/backgrounds/osr/", str_text(&base),
              (const char *)NULL);
    (void)osr_mkdir_p_root("/usr/share/backgrounds/osr");
    (void)osr_cp(str_text(wp), str_text(&sys), 1);
    (void)osr_chmod("0644", sys.p, 1);
    osr_infof("greeter background: %s", str_text(&sys));
    str_reset(wp);
    str_addz(wp, str_text(&sys));
    str_freev(&base, &sys, (Str *)NULL);
}

/* install_greeter_conf -- the greeter theme (§6b). The greeter needs the same
 * GTK theme + icons as the session, or the login screen is stock grey while
 * everything after it is themed. */
static void install_greeter_conf(void) {
    Str layer, wp, body;
    int is_temp = 0;

    str_init(&layer);
    if (!osr_theme_source(&layer, "lightdm", "lightdm-gtk-greeter.conf",
                          &is_temp)) {
        str_free(&layer);
        return;
    }
    osr_info("installing LightDM greeter theme");
    (void)osr_mkdir_p_root("/etc/lightdm");
    (void)osr_backup_once("/etc/lightdm/lightdm-gtk-greeter.conf", 1);

    str_initv(&wp, &body, (Str *)NULL);
    greeter_background(&wp);
    substitute(&body, str_text(&layer), str_text(&wp));
    (void)osr_write_root("/etc/lightdm/lightdm-gtk-greeter.conf",
                         str_text(&body));
    str_freev(&body, &wp, (Str *)NULL);
    if (is_temp) (void)unlink(str_text(&layer));
    str_free(&layer);
}

/* write_greeter_css -- css into <home>/.config/gtk-3.0/gtk.css, owned by the
 * lightdm account. */
static void write_greeter_css(const char *home, const char *css) {
    Str dir, dst, cfg;
    char *argv[5];
    char *buf;
    size_t len;

    str_initv(&dir, &dst, &cfg, (Str *)NULL);
    str_addzz(&dir, home, "/.config/gtk-3.0", (const char *)NULL);
    str_addzz(&dst, str_text(&dir), "/gtk.css", (const char *)NULL);
    osr_infof("installing greeter CSS into %s", str_text(&dst));
    (void)osr_mkdir_p_root(str_text(&dir));
    buf = slurp(css, &len);
    if (buf != NULL) {
        Str text;
        str_init(&text);
        str_add(&text, buf, len);
        (void)osr_write_root(str_text(&dst), str_text(&text));
        str_free(&text);
        free(buf);
    }

    /* GTK silently ignores a stylesheet it cannot read, and the greeter is not
     * root - the chown is what makes this file do anything. */
    str_addzz(&cfg, home, "/.config", (const char *)NULL);
    argv[0] = (char *)"chown";
    argv[1] = (char *)"-R";
    argv[2] = (char *)"lightdm:lightdm";
    argv[3] = cfg.p;
    argv[4] = NULL;
    if (osr_run_root_quiet(argv) != 0)
        osr_warnf("could not chown %s to lightdm - greeter CSS may be ignored",
                  str_text(&cfg));
    str_freev(&dir, &dst, &cfg, (Str *)NULL);
}

/* install_greeter_css -- the .conf only names a GTK theme; the rice palette
 * itself reaches the greeter through GTK's user stylesheet, which GTK3 reads
 * from the HOME of the user the greeter runs as (lightdm, /var/lib/lightdm).
 * There is no `css=` key in lightdm-gtk-greeter.conf - this is the whole
 * mechanism. */
static void install_greeter_css(void) {
    Str css, home;
    int is_temp = 0;

    str_init(&css);
    if (!osr_theme_source(&css, "lightdm", "gtk-greeter.css", &is_temp)) {
        str_free(&css);
        return;
    }
    str_init(&home);
    greeter_home(&home);
    if (dir_exists(str_text(&home)))
        write_greeter_css(str_text(&home), str_text(&css));
    else
        osr_warnf("no greeter home at %s - skipping greeter CSS",
                  str_text(&home));
    str_free(&home);
    if (is_temp) (void)unlink(str_text(&css));
    str_free(&css);
}

int osrm_lightdm(void) {
    static const char *const pkgs[] = { "lightdm", "lightdm-gtk-greeter",
                                        NULL };
    int ok;

    ok = osr_pkg_install_step("Installing LightDM", pkgs);
    write_vt_conf();
    free_vt1();
    install_greeter_conf();
    install_greeter_css();

    if (!osr_service_enable("lightdm"))
        osr_warn("could not enable lightdm (needs a real init)");
    return ok;
}
