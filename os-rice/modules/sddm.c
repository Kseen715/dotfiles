/* modules/sddm.c -- SDDM display manager + the rice's "glass" QML theme.
 * Theme + conf live in system paths (written as root); the service is enabled
 * through osr_service_enable (§8). Installs and lays down files in a
 * container, but only a real display exercises it (§9).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("sddm", sddm, OSR_POSIX, THEMABLE)

int osrm_sddm(void) {
    static const char *const pkgs[] = { "sddm", "qt6-5compat",
                                        "qt6-declarative", "qt6-svg", NULL };
    Str src, theme;
    char *argv[5];
    int ok;

    ok = osr_pkg_install_step("Installing SDDM", pkgs);

    /* SDDM's config and its theme are ROOT-owned by nature: the greeter runs
     * before any user session exists, so these are the one theme layer that
     * does not land in $HOME. */
    if (*osr_mod_theme_dir() != '\0') {
        str_initv(&src, &theme, (Str *)NULL);
        (void)osr_mkdir_p_root("/etc/sddm.conf.d");

        str_addzz(&src, osr_mod_theme_dir(), "/config/sddm/hyprland.main.conf",
                  (const char *)NULL);
        if (file_exists(str_text(&src)))
            (void)osr_cp(src.p, "/etc/sddm.conf.d/sddm.conf", 1);
        str_setz(&src, osr_mod_theme_dir(), "/config/sddm/theme.conf.user",
                 (const char *)NULL);
        if (file_exists(str_text(&src)))
            (void)osr_cp(src.p, "/etc/sddm.conf.d/theme.conf.user", 1);
        str_addzz(&theme, osr_mod_theme_dir(), "/config/sddm/glass-theme",
                  (const char *)NULL);
        if (dir_exists(str_text(&theme))) {
            (void)osr_mkdir_p_root("/usr/share/sddm/themes");
            argv[0] = (char *)"cp";
            argv[1] = (char *)"-rf";
            argv[2] = theme.p;
            argv[3] = (char *)"/usr/share/sddm/themes/";
            argv[4] = NULL;
            (void)osr_run_root(argv);
        }
        str_freev(&src, &theme, (Str *)NULL);
    }
    return osr_service_enable("sddm") && ok;
}
