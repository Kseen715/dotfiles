/* modules/htop.c -- htop process viewer. Native everywhere, no config.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("htop", htop, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(htop, "Installing htop", "htop")
