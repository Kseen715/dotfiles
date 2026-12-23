/* modules/wlogout.c -- wlogout logout menu (AUR) + rice-owned config dir.
 * POSIX, C89. Not in the default rice.list (wleave is used), kept as an
 * available alternative module.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>

OSR_MODULE("wlogout", wlogout, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_wlogout(void) {
    static const char *const pkgs[] = { "wlogout", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing wlogout (AUR)", pkgs);
    if (*osr_mod_theme_dir() != '\0') ok = osr_apply_config("wlogout") && ok;
    return ok;
}
