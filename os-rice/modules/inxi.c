/* modules/inxi.c -- inxi system information tool. Native on every target, no
 * config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_inxi(void) {
    static const char *const pkgs[] = { "inxi", NULL };
    return osr_pkg_install_step("Installing inxi", pkgs);
}
