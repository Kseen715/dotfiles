/* modules/ncdu.c -- ncdu disk usage viewer.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_ncdu(void) {
    static const char *const pkgs[] = { "ncdu", NULL };
    return osr_pkg_install_step("Installing ncdu", pkgs);
}
