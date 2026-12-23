/* modules/arandr.c -- display layout, the X11 replacement for nwg-displays
 * (i3-sugg §2). Two halves that belong together: arandr is the GUI you drag
 * monitors around in, autorandr is what remembers the result and re-applies it
 * on hotplug.
 *
 * After arranging a layout once, save it with `autorandr --save <name>`; the i3
 * config runs `autorandr --change` at startup so docking picks the profile up.
 * The udev hotplug hook ships with the package.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("arandr", arandr, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)
OSR_PACKAGES(arandr, "Installing arandr + autorandr", "arandr autorandr")
