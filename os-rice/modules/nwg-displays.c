/* modules/nwg-displays.c -- nwg-displays monitor layout tool. Native, no
 * config.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("nwg-displays", nwg_displays, OSR_POSIX, NOT_THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)
OSR_PACKAGES(nwg_displays, "Installing nwg-displays", "nwg-displays")
