/* modules/swaylock.c -- swaylock screen locker + rice-owned config. POSIX,
 * C89. Alternative locker (gtklock is default); kept as an available module.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_swaylock(void) {
    static const char *const pkgs[] = { "swaylock", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing swaylock", pkgs);
    /* The theme's own file, not a rendered template: this config is one block
     * of colours and nothing else reads it, so the theme owns the whole file,
     * and a theme that ships none leaves the package default alone. */
    return osr_install_theme_file("swaylock/config") && ok;
}
