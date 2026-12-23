/* modules/ncdu.c -- ncdu disk usage viewer.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("ncdu", ncdu, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(ncdu, "Installing ncdu", "ncdu")
