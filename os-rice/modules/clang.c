/* modules/clang.c -- the clang C compiler, from the distro package, which the
 * package manager keeps current.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_clang(void) {
    static const char *const pkgs[] = { "clang", NULL };
    return osr_pkg_install_step("Installing clang", pkgs);
}
