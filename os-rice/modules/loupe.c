/* modules/loupe.c -- Loupe image viewer. Native, no config. An available
 * module.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_loupe(void) {
    static const char *const pkgs[] = { "loupe", NULL };
    return osr_pkg_install_step("Installing Loupe", pkgs);
}
