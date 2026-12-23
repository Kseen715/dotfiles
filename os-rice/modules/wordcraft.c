/* modules/wordcraft.c -- WordCraft, documents.
 * The vendor's native package (provide_wordcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_wordcraft(void) {
    static const char *const pkgs[] = { "wordcraft", NULL };
    return osr_pkg_install_step("Installing WordCraft", pkgs);
}
