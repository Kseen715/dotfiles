/* modules/gridcraft.c -- GridCraft, spreadsheets.
 * The vendor's native package (provide_gridcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_gridcraft(void) {
    static const char *const pkgs[] = { "gridcraft", NULL };
    return osr_pkg_install_step("Installing GridCraft", pkgs);
}
