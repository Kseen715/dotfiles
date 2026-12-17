/* modules/onlyoffice.c -- ONLYOFFICE Desktop Editors (AUR). An available
 * module, not in the default rice.list.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_onlyoffice(void) {
    static const char *const pkgs[] = { "onlyoffice", NULL };
    return osr_pkg_install_step("Installing ONLYOFFICE (AUR)", pkgs);
}
