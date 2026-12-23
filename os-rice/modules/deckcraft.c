/* modules/deckcraft.c -- DeckCraft, presentations.
 * The vendor's native package (provide_deckcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_deckcraft(void) {
    static const char *const pkgs[] = { "deckcraft", NULL };
    return osr_pkg_install_step("Installing DeckCraft", pkgs);
}
