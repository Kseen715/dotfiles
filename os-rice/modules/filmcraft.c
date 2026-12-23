/* modules/filmcraft.c -- FilmCraft, video editing.
 * The vendor's native package (provide_filmcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_filmcraft(void) {
    static const char *const pkgs[] = { "filmcraft", NULL };
    return osr_pkg_install_step("Installing FilmCraft", pkgs);
}
