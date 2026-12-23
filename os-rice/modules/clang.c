/* modules/clang.c -- the clang C compiler, from the distro package, which the
 * package manager keeps current.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("clang", clang, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(clang, "Installing clang", "clang")
