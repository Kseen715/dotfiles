/* modules/mako.c -- mako notification daemon and its theme-owned config.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

int osrm_mako(void) {
    static const char *const pkgs[] = { "mako", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing mako", pkgs);
    /* A theme with no mako layer is not a failure: mako has its own
     * defaults. */
    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/mako/config", (const char *)NULL);
    (void)osr_install_theme_layer("mako", "config", str_text(&dst));
    str_free(&dst);
    return ok;
}
