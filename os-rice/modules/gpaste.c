/* modules/gpaste.c -- GPaste, the clipboard manager for GNOME sessions.
 *
 * GNOME-only by nature: on Wayland GPaste's daemon has no clipboard of its own
 * to watch. It reads the selection, and grabs its hotkeys, through its GNOME
 * Shell extension, so a GPaste whose extension is off records nothing.
 *
 * Outside GNOME the clipboard belongs to cliphist (Wayland/Hyprland) and copyq
 * (X11), and the GNOME half below is gated so this module is inert there.
 *
 * Where the distro package does not match the Shell (apt) or lacks the daemon
 * (Void), pkgmap routes to lib/build_source.c's source:provide_gpaste.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/gnome.h"

#include <stddef.h>
#include <stdlib.h>

OSR_MODULE("gpaste", gpaste, OSR_POSIX, NOT_THEMABLE)

#define GPASTE_UUID "GPaste@gnome-shell-extensions.gnome.org"

/* enable_extension -- osr_step's thunk: `gnome-extensions enable` GPaste's
 * extension, warning when it cannot (it needs a live session bus, which a run
 * over ssh or from a TTY lacks). Always 1: the settings still land in dconf,
 * and the Extensions app can switch it on later. */
static int enable_extension(void *ctx) {
    char *argv[4];
    (void)ctx;
    argv[0] = (char *)"gnome-extensions";
    argv[1] = (char *)"enable";
    argv[2] = (char *)GPASTE_UUID;
    argv[3] = NULL;
    if (osr_run_user_quiet(argv) == 0) return 1;
    osr_warn("could not enable the GPaste extension now - turn it on in the "
             "Extensions app (GPaste has no clipboard access without it)");
    return 1;
}

/* restart_daemon -- reload the user units and restart GPaste, so the running
 * daemon picks up the new schema, D-Bus service and typelib. */
static void restart_daemon(void) {
    char *argv[5];

    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"--user";
    argv[2] = (char *)"daemon-reload";
    argv[3] = NULL;
    (void)osr_run_user_quiet(argv);
    argv[2] = (char *)"restart";
    argv[3] = (char *)"org.gnome.GPaste.service";
    argv[4] = NULL;
    (void)osr_run_user_quiet(argv);
}

int osrm_gpaste(void) {
    static const char *const pkgs[] = { "gpaste", NULL };
    /* setting, value pairs. images-support is what lets a copied image into
     * the history, and it looks enabled but does nothing under a mismatched
     * extension: setting it again after the version fix makes it take effect.
     * The memory cap is upstream's 30 MiB raised to about a dozen screenshots.
     */
    static const char *const settings[] = { "images-support",
                                            "true",
                                            "rich-text-support",
                                            "true",
                                            "max-memory-usage",
                                            "200",
                                            NULL };
    char *argv[6];
    size_t i;
    int ok;

    ok = osr_pkg_install_step("Installing GPaste", pkgs);
    if (!osr_gnome_is_session()) return ok;

    ok = osr_step("Enabling the GPaste shell extension", enable_extension, NULL)
         && ok;
    for (i = 0; settings[i] != NULL; i += 2) {
        argv[0] = (char *)osr_gsettings();
        argv[1] = (char *)"set";
        argv[2] = (char *)"org.gnome.GPaste";
        argv[3] = (char *)settings[i];
        argv[4] = (char *)settings[i + 1];
        argv[5] = NULL;
        (void)osr_run_user(argv);
    }
    restart_daemon();
    return ok;
}
