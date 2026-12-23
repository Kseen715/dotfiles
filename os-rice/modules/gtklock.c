/* modules/gtklock.c -- gtklock GTK screen locker and its theme-owned config.
 * style.css carries a {{WALLPAPER_PATH}} placeholder, filled in with the rice's
 * installed wallpaper. .face (the lockscreen avatar) is seeded once and then
 * left to the user. C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>

OSR_MODULE("gtklock", gtklock, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_gtklock(void) {
    static const char *const pkgs[] = { "gtklock", "gtklock-userinfo-module",
                                        NULL };
    Str src, dst;
    int ok;

    ok = osr_pkg_install_step("Installing gtklock", pkgs);
    if (*osr_mod_theme_dir() == '\0') return ok;

    ok = osr_install_theme_file("gtklock/config.ini") && ok;

    /* The same installed wallpaper hyprpaper and hyprland get, so all three
     * paint one file. */
    str_initv(&src, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_theme_dir(), "/config/gtklock/style.css",
              (const char *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/gtklock/style.css",
              (const char *)NULL);
    if (file_exists(str_text(&src)))
        ok = osr_install_wallpaper_layer(str_text(&src), str_text(&dst)) && ok;

    str_setz(&src, osr_mod_theme_dir(), "/config/gtklock/.face",
             (const char *)NULL);
    str_setz(&dst, osr_mod_home(), "/.face", (const char *)NULL);
    if (file_exists(str_text(&src)))
        ok = osr_seed_once(str_text(&src), str_text(&dst)) && ok;

    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}
