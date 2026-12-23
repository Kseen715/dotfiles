/* modules/waylock.c -- waylock minimal screen locker + rice-owned config.
 * POSIX, C89. Alternative locker; available module.
 */
#include "../lib/module.h"

#include <stddef.h>

OSR_MODULE("waylock", waylock, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_waylock(void) {
    static const char *const pkgs[] = { "waylock", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing waylock", pkgs);
    /* The theme's own file, not a rendered template: this config is one block
     * of colours and nothing else reads it, so the theme owns the whole file,
     * and a theme that ships none leaves the package default alone. */
    return osr_install_theme_file("waylock/waylock.toml") && ok;
}
