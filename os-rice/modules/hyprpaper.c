/* modules/hyprpaper.c -- hyprpaper wallpaper daemon and its theme-owned
 * config. Setting the live wallpaper is osr_apply_wallpaper's job (§6); this
 * module installs the daemon and its config.
 *
 * hyprpaper.conf's `preload`/`wallpaper` need a real path, and hyprpaper does
 * NOT read the session's env, so a bare `$WALLPAPER_PATH` there resolves
 * against nothing. The config carries a {{WALLPAPER_PATH}} placeholder
 * instead, filled by osr_install_wallpaper_layer with the same installed path
 * gtklock and hyprland's `env =` line get, so the daemon, the locker and the
 * session agree on one file.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>

OSR_MODULE("hyprpaper", hyprpaper, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_hyprpaper(void) {
    static const char *const pkgs[] = { "hyprpaper", NULL };
    Str src, dst;
    int ok;

    ok = osr_pkg_install_step("Installing hyprpaper", pkgs);
    /* The wallpaper layer, not a plain one: hyprpaper.conf names the image, so
     * {{WALLPAPER_PATH}} has to be filled in as it is installed. */
    if (*osr_mod_theme_dir() != '\0') {
        str_initv(&src, &dst, (Str *)NULL);
        str_addzz(&src, osr_mod_theme_dir(), "/config/hypr/hyprpaper.conf",
                  (const char *)NULL);
        str_addzz(&dst, osr_mod_home(), "/.config/hypr/hyprpaper.conf",
                  (const char *)NULL);
        if (file_exists(str_text(&src)))
            ok = osr_install_wallpaper_layer(str_text(&src), str_text(&dst))
                 && ok;
        str_freev(&src, &dst, (Str *)NULL);
    }
    return ok;
}
