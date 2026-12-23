/* modules/hyprlock.c -- hyprlock screen locker and its theme-owned config.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("hyprlock", hyprlock, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_hyprlock(void) {
    static const char *const pkgs[] = { "hyprlock", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing hyprlock", pkgs);
    /* The theme's own file, not a rendered template: this config is one block
     * of colours and nothing else reads it, so the theme owns the whole file,
     * and a theme that ships none leaves the package default alone. */
    return osr_install_theme_file("hypr/hyprlock.conf") && ok;
}
