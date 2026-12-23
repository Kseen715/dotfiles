/* modules/cadcraft.c -- CadCraft, CAD.
 * The vendor's native package (provide_cadcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_cadcraft(void) {
    static const char *const pkgs[] = { "cadcraft", NULL };
    return osr_pkg_install_step("Installing CadCraft", pkgs);
}
