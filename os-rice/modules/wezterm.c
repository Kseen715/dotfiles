/* modules/wezterm.c -- WezTerm: package, the Nerd Font its glyphs need, the
 * dotfiles-owned .wezterm.lua, and the theme-owned palette.
 *
 * Where the package comes from is the maps' business. Every POSIX target
 * builds WezTerm from source (lib/pkgmap/any.map -> source:provide_wezterm,
 * upstream's documented route; there is no AppImage or flatpak path), which
 * runs the rust module first where there is no cargo (§4). Windows takes
 * scoop's nightly on x86_64, first removing the 20240203 stable build, and
 * reaches the same builder only on arm64, where upstream publishes nothing at
 * all.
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
#ifdef _WIN32
#include "../lib/ui.h"
#endif

#include <stddef.h>

OSR_MODULE("wezterm", wezterm, OSR_BOTH, THEMABLE)
/* The first Windows build with ConPTY, which WezTerm runs on. */
OSR_NEED("windows", ">=", "17763", NEED_FAIL)

#ifdef _WIN32
/* retire_stable -- uninstall the 20240203 build that scoop's and winget's
 * stable ids still ship; lib/pkgmap/windows.map says why it must go. 0, with
 * a warning, when an uninstall failed and that build stays. */
static int retire_stable(void) {
    char *probe[7];
    Str out;
    int ok = 1;

    str_init(&out);
    if (osr_scoop_prefix("wezterm", &out)
        && osr_run_step_cmd("Removing scoop's WezTerm 20240203",
                            "scoop uninstall wezterm")
               != 0)
        ok = 0;

    probe[0] = (char *)"winget";
    probe[1] = (char *)"list";
    probe[2] = (char *)"--id";
    probe[3] = (char *)"wez.wezterm";
    probe[4] = (char *)"-e";
    probe[5] = (char *)"--accept-source-agreements";
    probe[6] = NULL;
    if (osr_have_cmd("winget") && osr_run_capture(probe, &out)
        && osr_run_step_cmd("Removing winget's WezTerm 20240203",
                            "winget uninstall --id wez.wezterm -e --silent"
                            " --accept-source-agreements")
               != 0)
        ok = 0;
    str_free(&out);

    if (!ok)
        osr_warnf("wezterm: the crashing 20240203 build is still installed; "
                  "close every WezTerm window and rerun this module from "
                  "another terminal");
    return ok;
}
#endif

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
    int ok = 1;

#ifdef _WIN32
    ok = retire_stable();
#endif
    ok = osr_pkg_install_step("Installing WezTerm", pkgs) && ok;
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
