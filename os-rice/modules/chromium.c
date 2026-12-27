/* modules/chromium.c -- Chromium: the distro's package, or on Windows the
 * Hibbiki build, as the project itself ships no installer.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("chromium", chromium, OSR_BOTH, NOT_THEMABLE)
OSR_PACKAGES(chromium, "Installing Chromium", "chromium")
