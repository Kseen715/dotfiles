/* modules/zig.c -- Zig toolchain. POSIX, distro-agnostic, C89.
 * Native-first: native on arch/fedora/alpine/void and recent Ubuntu; Debian
 * and older Ubuntu get the official ziglang.org tarball (source:provide_zig
 * via apt.map).
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_zig(void) {
    static const char *const pkgs[] = { "zig", NULL };
    return osr_pkg_install_step("Installing Zig", pkgs);
}
