/* modules/serie.c -- serie, a rich git-commit-graph TUI. POSIX,
 * distro-agnostic, C89. Native on arch/alpine; everywhere else it is
 * installed from crates.io via the cargo: provider, so the Rust toolchain is
 * installed here first (manifest order is the dependency graph, §4).
 *
 * config.toml is a pure palette here (§5): serie has no include mechanism
 * and we ship no non-color settings, so the whole file is the rice-owned
 * theme layer (90-*, swapped on rice switch, §6). Rice override wins; the
 * dotfiles default covers a rice that ships none. In --module mode
 * OSR_THEME_DIR is whatever rice the theme picker resolved (§6).
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

int osrm_rust(void);

int osrm_serie(void) {
    static const char *const pkgs[] = { "serie", NULL };
    Str rhs, dst;
    int ok;

    /* serie is packaged almost nowhere, so on most targets it is a `cargo:`
     * row, and a cargo row needs a toolchain that nothing else in a minimal
     * rice installs. Pulling `rust` in HERE rather than listing it in every
     * rice keeps the dependency where the reason for it is. */
    str_init(&rhs);
    osr_pkgmap_resolve(&rhs, "serie");
    if (strncmp(str_text(&rhs), "cargo:", 6) == 0) (void)osrm_rust();
    str_free(&rhs);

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
