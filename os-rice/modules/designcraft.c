/* modules/designcraft.c -- DesignCraft, page layout.
 * The vendor's native package (provide_designcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_designcraft(void) {
    static const char *const pkgs[] = { "designcraft", NULL };
    return osr_pkg_install_step("Installing DesignCraft", pkgs);
}
