/* modules/figcraft.c -- FigCraft, interface design.
 * The vendor's native package (provide_figcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_figcraft(void) {
    static const char *const pkgs[] = { "figcraft", NULL };
    return osr_pkg_install_step("Installing FigCraft", pkgs);
}
