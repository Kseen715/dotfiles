/* modules/redshift.c -- color temperature, the X11 replacement for luminance /
 * gammastep (i3-sugg §2). Config is dotfiles-owned: it is a personal preference
 * (latitude, day/night temperature), not a rice theme, so a rice switch leaves
 * it alone.
 *
 * Without a location redshift refuses to start, so the shipped config sets one
 * explicitly rather than relying on geoclue, which needs a D-Bus provider that
 * i3 does not run.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("redshift", redshift, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

int osrm_redshift(void) {
    static const char *const pkgs[] = { "redshift", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing redshift", pkgs);
    return osr_install_dotfile("redshift/redshift.conf",
                               ".config/redshift.conf")
           && ok;
}
