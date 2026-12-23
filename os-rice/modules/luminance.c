/* modules/luminance.c -- Luminance brightness controller: the AUR package on
 * Arch, the upstream release's .deb or .rpm elsewhere.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("luminance", luminance, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_FAIL)
OSR_NEED("arch", "==", "x86_64", NEED_FAIL)
OSR_NEED("session", "==", "wayland", NEED_HINT)
OSR_RELEASE(luminance, "Luminance", "sidevesh/Luminance", "luminance-deps",
            "luminance-{version}{pkg}", "", RELEASE_PACKAGE)
OSR_PACKAGES(luminance, "Installing Luminance", "luminance")
