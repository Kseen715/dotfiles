/* modules/htop.c -- htop process viewer. Native everywhere, no config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_htop(void) {
    static const char *const pkgs[] = { "htop", NULL };
    return osr_pkg_install_step("Installing htop", pkgs);
}
