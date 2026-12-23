/* modules/vectorcraft.c -- VectorCraft, vector drawing.
 * The vendor's native package (provide_vectorcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_vectorcraft(void) {
    static const char *const pkgs[] = { "vectorcraft", NULL };
    return osr_pkg_install_step("Installing VectorCraft", pkgs);
}
