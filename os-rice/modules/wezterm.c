/* modules/wezterm.c -- WezTerm: package, the Nerd Font its glyphs need, the
 * dotfiles-owned .wezterm.lua, and the theme-owned palette.
 *
 * Where the package comes from is the maps' business. Every POSIX target
 * builds WezTerm from source (lib/pkgmap/any.map -> source:provide_wezterm,
 * upstream's documented route; there is no AppImage or flatpak path), so a
 * rice must list `rust` before `wezterm`: manifest order is the dependency
 * graph (§4). Windows takes winget's build on x86_64 and reaches the same
 * builder only on arm64, where upstream publishes nothing at all.
 *
 * Config is split by ownership (§5), the same shape as foot and ghostty:
 *
 *   .wezterm.lua           dotfiles-owned (10-layer), overwritten on update
 *   colors/osr-rice.toml   theme-owned palette (90-layer), swapped on a rice
 *                          or theme switch (§6), falling back to the dotfiles
 *                          default when a theme ships none
 *
 * The base .wezterm.lua selects `color_scheme = "osr-rice"` when that file is
 * present: WezTerm's config is Lua with no include directive, so its own
 * custom-color-scheme directory is what lets the palette swap on its own.
 *
 * What it must install and configure is stated in test/unit_c/terminals_test.c.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/fonts.h"

#include <stddef.h>

int osrm_wezterm(void) {
    /* unzip and fontconfig are the font install's own dependencies on POSIX;
     * on Windows a package manager installs the font and the map has no row
     * for either. */
#ifndef _WIN32
    static const char *const pkgs[] = { "wezterm", "unzip", "fontconfig",
                                        NULL };
#else
    static const char *const pkgs[] = { "wezterm", NULL };
#endif
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing WezTerm", pkgs);
    ok = osr_step_nerd_font() && ok;

    ok = osr_install_dotfile("wezterm/.wezterm.lua", ".wezterm.lua") && ok;

    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/wezterm/colors/osr-rice.toml",
              (const char *)NULL);
    if (!osr_install_theme_layer("wezterm", "wezterm-theme.toml",
                                 str_text(&dst)))
        ok = osr_install_dotfile("wezterm/wezterm-theme.toml",
                                 ".config/wezterm/colors/osr-rice.toml")
             && ok;
    str_free(&dst);

    if (ok) osr_successf("wezterm: themed as '%s'", osr_mod_theme());
    return ok;
}
