/* modules/flameshot.c -- screenshots, the X11 replacement for
 * grim+slurp (i3-sugg §2). flameshot is the annotate-and-share GUI; maim+slop
 * are the scriptable pair the i3 bindings use for "region straight to
 * clipboard", which flameshot cannot do without opening its editor.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("flameshot", flameshot, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)
OSR_PACKAGES(flameshot, "Installing screenshot tools",
             "flameshot maim slop xclip")
