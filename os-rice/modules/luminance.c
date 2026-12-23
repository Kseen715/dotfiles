/* modules/luminance.c -- Luminance brightness controller (AUR).
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("luminance", luminance, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)
OSR_PACKAGES(luminance, "Installing Luminance (AUR)", "luminance")
