/* modules/inxi.c -- inxi system information tool. Native on every target, no
 * config.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("inxi", inxi, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(inxi, "Installing inxi", "inxi")
