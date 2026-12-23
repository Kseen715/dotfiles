/* modules/starship.c -- the Starship prompt, the same four steps on both
 * systems (the oh-my-posh module runs it too on Windows):
 *
 * package        native where available, script: fallback on Fedora and older
 *                Ubuntu (see the maps); winget's on Windows
 * Nerd Font      the glyphs the prompt's icons need (lib/fonts.c)
 * osrvv          the program every [custom.<lang>] module in starship.toml
 *                runs to print a toolchain version (modules/osrvv.c). Built
 *                here, not left to manifest order: a starship without it
 *                renders a prompt with holes in it
 * starship.toml  the dotfiles base (starship/starship.toml) with only the
 *                palette swapped per theme. Composed, not layered, because
 *                starship.toml has no include directive: base body, then the
 *                theme's starship.palette.toml [palettes.theme] table (§5,
 *                §6). A theme that ships no palette gets the base's default.
 *
 * The prompt is wired into the shell by the theme-owned 90-theme.zsh on POSIX
 * and by PowerShell7-profile's profile.ps1 on Windows, so a manifest lists
 * starship before zsh.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"
#include "../lib/fonts.h"

#include <stddef.h>

OSR_MODULE("starship", starship, OSR_BOTH, THEMABLE)
/* starship.toml is what runs osrvv. */
OSR_NEED("module", "==", "osrvv", NEED_WARN)

/* install_config -- ~/.config/starship.toml: the dotfiles base composed with
 * the theme's palette, or the base alone when the theme ships none. 1 when
 * there is no base to install. */
static int install_config(void) {
    Str base, dst, pal;
    int is_temp = 0;
    int ok = 1;

    str_initv(&base, &dst, &pal, (Str *)NULL);
    str_addzz(&base, osr_mod_dotfiles(), "/starship/starship.toml",
              (const char *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/starship.toml",
              (const char *)NULL);
    if (file_exists(str_text(&base))) {
        if (osr_theme_source(&pal, "starship", "starship.palette.toml",
                             &is_temp)) {
            ok = osr_compose_starship_config(str_text(&base), str_text(&pal),
                                             str_text(&dst));
            if (is_temp) remove(str_text(&pal));
        } else {
            ok = osr_install_layer(str_text(&base), str_text(&dst));
        }
    }
    str_freev(&base, &dst, &pal, (Str *)NULL);
    return ok;
}

int osrm_starship(void) {
    /* unzip and fontconfig: the Nerd Font install's own dependencies on
     * POSIX. Without them the first run skips the font, a later module drags
     * unzip in, and the second run downloads 120 MiB: an idempotency break.
     * On Windows the font's package manager brings its own. */
#ifndef _WIN32
    static const char *const pkgs[] = { "starship", "unzip", "fontconfig",
                                        NULL };
#else
    static const char *const pkgs[] = { "starship", NULL };
#endif
    int ok;

    ok = osr_pkg_install_step("Installing Starship prompt", pkgs);
    ok = osr_step_nerd_font() && ok;
    return install_config() && ok;
}
