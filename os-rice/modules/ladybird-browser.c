/* modules/ladybird-browser.c -- Ladybird, the browser with an engine of its
 * own. Alpha software: pages break and it crashes.
 *
 * From the project's repository on Ubuntu LTS and Fedora, the AUR on Arch, and
 * its AppImage, unpacked, elsewhere. There is no Windows release.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("ladybird-browser", ladybird_browser, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
/* The newest symbol version the AppImage asks for (objdump -T). */
OSR_NEED("glibc", ">=", "2.38", NEED_FAIL)
OSR_PACKAGES(ladybird_browser, "Installing Ladybird", "ladybird")
