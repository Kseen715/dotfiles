/* modules/zig.c -- Zig toolchain. POSIX, distro-agnostic, C89.
 * Native-first: native on arch/fedora/alpine/void and recent Ubuntu; Debian
 * and older Ubuntu get the official ziglang.org tarball (source:provide_zig
 * via apt.map).
 */
#include "../lib/module.h"

OSR_MODULE("zig", zig, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(zig, "Installing Zig", "zig")
