/* modules/hyprcursor.c -- hyprcursor and the Bibata cursor theme (AUR). The
 * theme is copied into the user's icon dir; gsettings/flatpak overrides are
 * best-effort (only when those tools exist).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/gnome.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("hyprcursor", hyprcursor, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

/* point_toolkits_at -- make GTK (gsettings) and flatpak apps use the Bibata
 * cursor in icons, each only where its tool exists: a bare WM has neither,
 * and neither is worth failing the module over. */
static void point_toolkits_at(const char *icons) {
    Str themes, share;
    char *argv[6];

    if (osr_have_cmd(osr_gsettings())) {
        argv[0] = (char *)osr_gsettings();
        argv[1] = (char *)"set";
        argv[2] = (char *)"org.gnome.desktop.interface";
        argv[3] = (char *)"cursor-theme";
        argv[4] = (char *)"Bibata-Modern-Ice";
        argv[5] = NULL;
        (void)osr_run_user_quiet(argv);
        argv[3] = (char *)"cursor-size";
        argv[4] = (char *)"24";
        (void)osr_run_user_quiet(argv);
    }
    if (!osr_have_cmd("flatpak")) return;
    str_initv(&themes, &share, (Str *)NULL);
    str_addzz(&themes, "--filesystem=", osr_mod_home(), "/.themes:ro",
              (const char *)NULL);
    str_addzz(&share, "--filesystem=", icons, ":ro", (const char *)NULL);
    argv[0] = (char *)"flatpak";
    argv[1] = (char *)"override";
    argv[2] = (char *)"--user";
    argv[3] = themes.p;
    argv[4] = share.p;
    argv[5] = NULL;
    (void)osr_run_user_quiet(argv);
    str_freev(&themes, &share, (Str *)NULL);
}

int osrm_hyprcursor(void) {
    static const char *const pkgs[] = { "hyprcursor", NULL };
    static const char *const bibata[] = { "bibata-cursor-theme", NULL };
    Str icons, dst;
    char *argv[5];
    int ok;

    ok = osr_pkg_install_step("Installing hyprcursor", pkgs);
    ok = osr_pkg_install_step("Installing Bibata cursor theme (AUR)", bibata)
         && ok;

    str_initv(&icons, &dst, (Str *)NULL);
    str_addzz(&icons, osr_mod_home(), "/.local/share/icons",
              (const char *)NULL);
    ok = osr_mkdir_p(str_text(&icons)) && ok;
    /* A copy into the user's icon dir, not a symlink: a flatpak reads it
     * through the --filesystem grant, which does not follow links out of
     * it. */
    if (dir_exists("/usr/share/icons/Bibata-Modern-Ice")) {
        str_addzz(&dst, str_text(&icons), "/", (const char *)NULL);
        argv[0] = (char *)"cp";
        argv[1] = (char *)"-rf";
        argv[2] = (char *)"/usr/share/icons/Bibata-Modern-Ice";
        argv[3] = dst.p;
        argv[4] = NULL;
        (void)osr_run_user(argv);
    }

    point_toolkits_at(str_text(&icons));
    str_freev(&icons, &dst, (Str *)NULL);
    return ok;
}
