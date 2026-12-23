/* modules/paru.c -- bootstrap the paru AUR helper. lib/pkg.c runs this module
 * by itself before the first aur: package on a box with no helper (§4). paru
 * resolves via pacman.map to source:provide_paru, so the package install
 * builds it from the AUR once and skips it on a rerun.
 * Arch-only: skipped on every other manager.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("paru", paru, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "pacman", NEED_SKIP)

int osrm_paru(void) {
    static const char *const pkgs[] = { "paru", NULL };

    return osr_pkg_install_step("Bootstrapping paru (AUR helper)", pkgs);
}
