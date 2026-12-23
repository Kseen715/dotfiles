/* modules/serie.c -- serie, a rich git-commit-graph TUI. Native on
 * arch/alpine; everywhere else it is installed from crates.io via the cargo:
 * provider, which runs the rust module first where there is no cargo.
 *
 * config.toml is a pure palette here (§5): serie has no include mechanism
 * and we ship no non-color settings, so the whole file is the rice-owned
 * theme layer (90-*, swapped on rice switch, §6). Rice override wins; the
 * dotfiles default covers a rice that ships none.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("serie", serie, OSR_POSIX, THEMABLE)

int osrm_serie(void) {
    static const char *const pkgs[] = { "serie", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing serie", pkgs);

    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/serie/config.toml",
              (const char *)NULL);
    if (!osr_install_theme_layer("serie", "config.toml", str_text(&dst)))
        ok = osr_install_dotfile("serie/config.toml",
                                 ".config/serie/config.toml")
             && ok;
    str_free(&dst);
    return ok;
}
