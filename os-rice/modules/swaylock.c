/* modules/swaylock.c -- the swaylock screen locker and the theme's config for
 * it: an alternative to gtklock, the default locker. POSIX, C89.
 */
#include "../lib/module.h"

#include <stddef.h>

OSR_MODULE("swaylock", swaylock, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_swaylock(void) {
    static const char *const pkgs[] = { "swaylock", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing swaylock", pkgs);
    /* The theme's own file, not a rendered template: this config is one block
     * of colours and nothing else reads it, so the theme owns the whole file,
     * and a theme that ships none leaves the package default alone. */
    return osr_install_theme_file("swaylock/config") && ok;
}
