/* modules/hypridle.c -- hypridle idle daemon and its theme-owned config.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("hypridle", hypridle, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_hypridle(void) {
    static const char *const pkgs[] = { "hypridle", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing hypridle", pkgs);
    /* The theme's own file, not a rendered template: this config is one block
     * of colours and nothing else reads it, so the theme owns the whole file,
     * and a theme that ships none leaves the package default alone. */
    return osr_install_theme_file("hypr/hypridle.conf") && ok;
}
