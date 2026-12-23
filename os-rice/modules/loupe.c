/* modules/loupe.c -- Loupe image viewer. Native, no config. An available
 * module.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("loupe", loupe, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(loupe, "Installing Loupe", "loupe")
