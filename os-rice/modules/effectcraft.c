/* modules/effectcraft.c -- EffectCraft, motion graphics and effects.
 * The vendor's native package (provide_effectcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_effectcraft(void) {
    static const char *const pkgs[] = { "effectcraft", NULL };
    return osr_pkg_install_step("Installing EffectCraft", pkgs);
}
