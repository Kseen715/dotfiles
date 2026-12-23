/* modules/wleave.c -- wleave logout menu (AUR) + rice-owned config dir.
 * POSIX, C89. scdoc is a native build/man dep. The config dir (layout,
 * style.css, icons) is rice-owned (§6), copied whole.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>

OSR_MODULE("wleave", wleave, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_wleave(void) {
    static const char *const pkgs[] = { "wleave", "scdoc", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing wleave (AUR)", pkgs);
    if (*osr_mod_theme_dir() != '\0') ok = osr_apply_config("wleave") && ok;
    return ok;
}
