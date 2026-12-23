/* modules/lightcraft.c -- LightCraft, photo development.
 * The vendor's native package (provide_lightcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_lightcraft(void) {
    static const char *const pkgs[] = { "lightcraft", NULL };
    return osr_pkg_install_step("Installing LightCraft", pkgs);
}
