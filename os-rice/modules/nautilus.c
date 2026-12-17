/* modules/nautilus.c -- GNOME Files (Nautilus) file manager. Native, no
 * config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_nautilus(void) {
    static const char *const pkgs[] = { "nautilus", NULL };
    return osr_pkg_install_step("Installing Nautilus", pkgs);
}
