/* modules/go.c -- Go toolchain. Native-first: the distro package is used
 * everywhere (updatable via the package manager). The name differs (dnf/apt
 * call it `golang`, others `go`), resolved by pkgmap.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("go", go, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(go, "Installing Go", "go")
