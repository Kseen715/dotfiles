/* modules/soundcraft.c -- SoundCraft, audio editing.
 * The vendor's native package (provide_soundcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_soundcraft(void) {
    static const char *const pkgs[] = { "soundcraft", NULL };
    return osr_pkg_install_step("Installing SoundCraft", pkgs);
}
