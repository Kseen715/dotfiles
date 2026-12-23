/* modules/hyprpicker.c -- hyprpicker color picker. Native on Arch, no config.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("hyprpicker", hyprpicker, OSR_POSIX, NOT_THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)
OSR_PACKAGES(hyprpicker, "Installing hyprpicker", "hyprpicker")
