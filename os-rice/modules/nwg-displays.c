/* modules/nwg-displays.c -- nwg-displays monitor layout tool. Native, no
 * config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_nwg_displays(void) {
    static const char *const pkgs[] = { "nwg-displays", NULL };
    return osr_pkg_install_step("Installing nwg-displays", pkgs);
}
