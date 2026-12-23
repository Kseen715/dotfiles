/* modules/onlyoffice.c -- ONLYOFFICE Desktop Editors: the AUR on Arch, the
 * vendor's own repository on Debian, Ubuntu and Fedora. An available module,
 * not in the default rice.list.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("onlyoffice", onlyoffice, OSR_POSIX, NOT_THEMABLE)
/* The vendor builds deb and rpm packages only. */
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_FAIL)
OSR_PACKAGES(onlyoffice, "Installing ONLYOFFICE", "onlyoffice")
