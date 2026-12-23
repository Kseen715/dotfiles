/* modules/photocraft.c -- PhotoCraft, image editing.
 * The vendor's native package (provide_photocraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_photocraft(void) {
    static const char *const pkgs[] = { "photocraft", NULL };
    return osr_pkg_install_step("Installing PhotoCraft", pkgs);
}
