/* modules/feh.c -- wallpaper setter, the X11 replacement for hyprpaper
 * (i3-sugg §2). feh has no daemon: it paints the root window once and exits, so
 * the i3 config re-runs it on every start. xcolor is the X11 hyprpicker.
 *
 * The wallpaper itself is installed and painted by osr_apply_wallpaper at the
 * end of a rice run (§6a); this module only provides the setter.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("feh", feh, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)
OSR_PACKAGES(feh, "Installing feh + xcolor", "feh xcolor")
