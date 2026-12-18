/* lib/reload.c -- tell the running desktop to re-read what just changed. See
 * lib/reload.h.
 *
 * The Windows branch at the bottom is empty on purpose: Explorer reads its
 * settings once at startup, so there is nothing to signal, and the honest
 * instruction is "sign out" (modules/win-tweaks.c), not a reload that quietly
 * does nothing or a restart of the user's shell.
 *
 * C89 + POSIX.
 */
#ifndef _WIN32

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "module.h"
#include "gnome.h"

#include "cmds.h"
#include "reload.h"

/* What has been reloaded so far, for the closing line. */
static Str g_reloaded;
static int g_reloaded_ready = 0;

/* reloaded_init -- make g_reloaded usable, once. */
static void reloaded_init(void) {
    if (!g_reloaded_ready) {
        str_init(&g_reloaded);
        g_reloaded_ready = 1;
    }
}

/* reloaded_add -- note one more reloaded program for the closing line. */
static void reloaded_add(const char *label) {
    reloaded_init();
    if (g_reloaded.len > 0) str_addc(&g_reloaded, ' ');
    str_addz(&g_reloaded, label);
}

/* home_of -- ${OSR_HOME:-$HOME}, the home whose dotfiles were just swapped. */
static const char *home_of(void) {
    const char *h = env_str("OSR_HOME", "");
    return h[0] != '\0' ? h : env_str("HOME", "");
}

/* target_uid -- the uid pgrep is asked about: the account being riced, falling
 * back to whoever is running when that name resolves to nothing. */
static long target_uid(void) {
    const char *user = env_str("OSR_USER", "");
    if (user[0] != '\0') {
        struct passwd *pw = getpwnam(user);
        if (pw != NULL) return (long)pw->pw_uid;
    }
    return (long)getuid();
}

/* field_eq -- does whitespace-separated field n (1-based) of this line equal
 * name? n == 0 asks for the last field. */
static int field_eq(const Line *line, int n, const char *name) {
    const char *p = line->start;
    const char *end = line->start + line->len;
    size_t want = strlen(name);
    const char *fs = NULL;
    size_t flen = 0;
    int idx = 0;

    for (;;) {
        const char *start;
        while (p < end && is_space(*p)) p++;
        if (p >= end) break;
        start = p;
        while (p < end && !is_space(*p)) p++;
        idx++;
        if (n == 0 || idx == n) {
            fs = start;
            flen = (size_t)(p - start);
            if (n != 0) break;
        }
    }
    return fs != NULL && flen == want && memcmp(fs, name, want) == 0;
}

/* running -- is a process by that name alive for this user? pgrep is not on
 * every minimal image, so a ps scan is the fallback. */
static int running(const char *name) {
    char *argv[6];
    char uid[32];
    Str out;
    size_t pos = 0;
    Line line;
    int found = 0;

    if (osr_have_cmd("pgrep")) {
        sprintf(uid, "%ld", target_uid());
        argv[0] = (char *)"pgrep";
        argv[1] = (char *)"-u";
        argv[2] = uid;
        argv[3] = (char *)"-x";
        argv[4] = (char *)name;
        argv[5] = NULL;
        return osr_run_quiet(argv) == 0;
    }

    argv[0] = (char *)"ps";
    argv[1] = (char *)"-e";
    argv[2] = NULL;
    str_init(&out);
    (void)osr_run_capture(argv, &out);
    while (!found && next_line(str_text(&out), out.len, &pos, &line)) {
        /* the command column of `ps -e`: the last field, or the fourth */
        if (field_eq(&line, 0, name) || field_eq(&line, 4, name)) found = 1;
    }
    str_free(&out);
    return found;
}

/* try_reload -- run a reloader and log it; a failure is only logged. */
static void try_reload(const char *label, char *const argv[]) {
    if (osr_run_quiet(argv) == 0) {
        osr_debugf("reload: %s", label);
        reloaded_add(label);
        return;
    }
    osr_debugf("reload: %s failed (ignored)", label);
}

/* signal_reload -- try_reload of `pkill <sig> -x <proc>`. */
static void signal_reload(const char *label, const char *sig,
                          const char *proc) {
    char *argv[5];

    argv[0] = (char *)"pkill";
    argv[1] = (char *)sig;
    argv[2] = (char *)"-x";
    argv[3] = (char *)proc;
    argv[4] = NULL;
    try_reload(label, argv);
}

/* merge_xresources -- `xrdb -merge ~/.Xresources`, when there is one. */
static void merge_xresources(void) {
    char *argv[4];
    Str xres;

    str_init(&xres);
    str_addzz(&xres, home_of(), "/.Xresources", (const char *)NULL);
    if (file_exists(str_text(&xres)) && osr_have_cmd("xrdb")) {
        argv[0] = (char *)"xrdb";
        argv[1] = (char *)"-merge";
        argv[2] = (char *)str_text(&xres);
        argv[3] = NULL;
        try_reload("xrdb", argv);
    }
    str_free(&xres);
}

/* reload_polybar -- polybar has no reload IPC: its module's launch.sh brings
 * the bars back with the new colors.ini, and SIGUSR1 is the fallback. */
static void reload_polybar(void) {
    char *argv[2];
    Str launch;

    str_init(&launch);
    str_addzz(&launch, home_of(), "/.config/polybar/launch.sh",
              (const char *)NULL);
    if (access(str_text(&launch), X_OK) == 0) {
        argv[0] = (char *)str_text(&launch);
        argv[1] = NULL;
        try_reload("polybar", argv);
    } else {
        signal_reload("polybar", "-USR1", "polybar");
    }
    str_free(&launch);
}

int osr_reload_x11(void) {
    char *argv[4];

    if (env_str("DISPLAY", "")[0] == '\0') return 1;

    /* i3, rofi and xterm read their colors from the X server's database, so
     * the merge comes before the WM re-reads its config. */
    merge_xresources();

    if (osr_have_cmd("i3-msg") && running("i3")) {
        /* `restart`, not `reload`, re-reads colors and re-execs the bar; i3
         * keeps the layout and every client across it. */
        argv[0] = (char *)"i3-msg";
        argv[1] = (char *)"-q";
        argv[2] = (char *)"restart";
        argv[3] = NULL;
        try_reload("i3", argv);
    }

    if (running("polybar")) reload_polybar();
    if (running("picom")) signal_reload("picom", "-USR1", "picom");
    /* xsettingsd carries the GTK theme name to running apps. */
    if (running("xsettingsd"))
        signal_reload("xsettingsd", "-HUP", "xsettingsd");
    return 1;
}

int osr_reload_wayland(void) {
    char *argv[3];

    if (env_str("WAYLAND_DISPLAY", "")[0] == '\0') return 1;

    if (osr_have_cmd("hyprctl") && running("Hyprland")) {
        argv[0] = (char *)"hyprctl";
        argv[1] = (char *)"reload";
        argv[2] = NULL;
        try_reload("hyprland", argv);
    }

    /* SIGUSR2: waybar's SIGUSR1 hides the bar, which looks like a crash. */
    if (running("waybar")) signal_reload("waybar", "-USR2", "waybar");
    return 1;
}

int osr_reload_notify(void) {
    char *argv[3];

    if (osr_have_cmd("dunstctl") && running("dunst")) {
        argv[0] = (char *)"dunstctl";
        argv[1] = (char *)"reload";
        argv[2] = NULL;
        try_reload("dunst", argv);
    }

    /* mako gained `makoctl reload` in 1.7; older builds re-read on SIGUSR2. */
    if (osr_have_cmd("makoctl") && running("mako")) {
        argv[0] = (char *)"makoctl";
        argv[1] = (char *)"reload";
        argv[2] = NULL;
        if (osr_run_quiet(argv) == 0)
            reloaded_add("mako");
        else
            signal_reload("mako", "-USR2", "mako");
    }
    return 1;
}

int osr_reload_gtk(void) {
    static const char *iface = "org.gnome.desktop.interface";
    char *argv[6];
    Str theme;

    if (!osr_have_cmd(osr_gsettings())) return 1;

    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"get";
    argv[2] = (char *)iface;
    argv[3] = (char *)"gtk-theme";
    argv[4] = NULL;
    str_init(&theme);
    if (!osr_run_capture(argv, &theme)) str_reset(&theme);
    str_trim_trailing(&theme, '\n');

    /* Set it to something else and back: GTK only reacts to a change, and
     * after a theme swap the name is usually the same while its files are
     * not. `get` printed GVariant text, which `set` parses, so the value goes
     * back verbatim and never through a shell. */
    if (theme.len > 0) {
        argv[1] = (char *)"set";
        argv[4] = (char *)"Adwaita";
        argv[5] = NULL;
        if (osr_run_quiet(argv) == 0) {
            argv[4] = (char *)str_text(&theme);
            try_reload("gtk", argv);
        } else {
            osr_debugf("reload: gtk failed (ignored)");
        }
    }
    str_free(&theme);
    return 1;
}

int osr_reload_all(void) {
    reloaded_init();
    g_reloaded.len = 0;

    /* No display server (a container, ssh, CI): nothing to repaint, and a
     * dconf write there would be a mutation nobody asked for. */
    if (env_str("DISPLAY", "")[0] == '\0'
        && env_str("WAYLAND_DISPLAY", "")[0] == '\0') {
        osr_infof("no display server - layers are on disk for the next start");
        return 1;
    }

    osr_reload_x11();
    osr_reload_wayland();
    osr_reload_notify();
    osr_reload_gtk();

    if (g_reloaded.len > 0)
        osr_infof("reloaded: %s", str_text(&g_reloaded));
    else
        osr_infof(
            "nothing running to reload (layers are on disk for the next start)");
    return 1;
}

/* reload_usage -- the `osr reload` help, on stderr; returns 2. */
static int reload_usage(void) {
    fputs("usage: osr reload [all|x11|wayland|notify|gtk]\n\n", stderr);
    fputs("  all       every reloader that applies to this session (default)\n",
          stderr);
    fputs("  x11       X resources, the i3 stack, the X compositor\n", stderr);
    fputs("  wayland   the Hyprland stack\n", stderr);
    fputs("  notify    dunst / mako\n", stderr);
    fputs("  gtk       the GTK theme name, for apps already running\n", stderr);
    return 2;
}

int osr_reload_main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "all";

    if (argc > 2) return reload_usage();
    if (strcmp(what, "all") == 0) {
        osr_reload_all();
        return 0;
    }
    if (strcmp(what, "x11") == 0) {
        osr_reload_x11();
        return 0;
    }
    if (strcmp(what, "wayland") == 0) {
        osr_reload_wayland();
        return 0;
    }
    if (strcmp(what, "notify") == 0) {
        osr_reload_notify();
        return 0;
    }
    if (strcmp(what, "gtk") == 0) {
        osr_reload_gtk();
        return 0;
    }
    return reload_usage();
}

#else /* _WIN32 */

#include <stdio.h>

#include "common.h"
#include "cmds.h"
#include "reload.h"

/* Nothing to signal (see the file header); "nothing to reload" is not a
 * failure, so each returns 1. */
int osr_reload_x11(void) { return 1; }
int osr_reload_wayland(void) { return 1; }
int osr_reload_notify(void) { return 1; }
int osr_reload_gtk(void) { return 1; }
int osr_reload_all(void) { return 1; }

int osr_reload_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    fputs(
        "osr reload: nothing here re-reads its config on a signal -- sign out "
        "for Explorer and taskbar settings to take effect\n",
        stderr);
    return 0;
}

#endif /* _WIN32 */
