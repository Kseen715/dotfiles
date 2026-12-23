/* modules/noctty.c -- noctty, the native Windows terminal on Ghostty's core:
 * package, the Nerd Font its glyphs need, and the Ghostty config. Windows
 * only.
 *
 * noctty keeps Ghostty's whole config surface (keys it cannot act on load
 * without error), so it reads the same two layers as modules/ghostty.c,
 * split by ownership the same way (§5):
 *
 *   config.ghostty   dotfiles ghostty/config (10-layer), overwritten on update
 *   ghostty-theme    theme-owned palette (90-layer), included by the base and
 *                    swapped on a rice or theme switch (§6), falling back to
 *                    the dotfiles default when a theme ships none
 *
 * Both go to %LOCALAPPDATA%\noctty, the only config directory noctty reads
 * outside portable mode, beside the `ghostty-features` the base includes.
 * modules/ghostty.c picks that list by the installed version; here it is
 * fixed, since every noctty release knows all three features, and its
 * PowerShell `ssh` wrapper is what carries ssh-env and ssh-terminfo.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/fonts.h"

#include <stddef.h>

OSR_MODULE("noctty", noctty, OSR_WINDOWS, THEMABLE)

#ifdef _WIN32

static const char FEATURES[] =
    "shell-integration-features = ssh-env,ssh-terminfo,sudo\n";

/* config_dir -- %LOCALAPPDATA%\noctty into out (reset first), or the home's
 * AppData\Local when LOCALAPPDATA is unset. */
static void config_dir(Str *out) {
    const char *local = env_str("LOCALAPPDATA", "");

    str_reset(out);
    if (*local != '\0')
        str_addzz(out, local, "/noctty", (const char *)NULL);
    else
        str_addzz(out, osr_mod_home(), "/AppData/Local/noctty",
                  (const char *)NULL);
}

int osrm_noctty(void) {
    static const char *const pkgs[] = { "noctty", NULL };
    Str dir, src, dst;
    int ok;

    ok = osr_pkg_install_step("Installing noctty", pkgs);
    ok = osr_step_nerd_font() && ok;

    str_initv(&dir, &src, &dst, (Str *)NULL);
    config_dir(&dir);
    str_addzz(&src, osr_mod_dotfiles(), "/ghostty/config", (const char *)NULL);
    str_addzz(&dst, str_text(&dir), "/config.ghostty", (const char *)NULL);
    ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;

    str_setz(&dst, str_text(&dir), "/ghostty-features", (const char *)NULL);
    ok = osr_write_user(str_text(&dst), FEATURES) && ok;

    str_setz(&dst, str_text(&dir), "/ghostty-theme", (const char *)NULL);
    if (!osr_install_theme_layer("ghostty", "ghostty-theme", str_text(&dst))) {
        str_setz(&src, osr_mod_dotfiles(), "/ghostty/ghostty-theme",
                 (const char *)NULL);
        ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
    }
    str_freev(&dir, &src, &dst, (Str *)NULL);

    if (ok) osr_successf("noctty: themed as '%s'", osr_mod_theme());
    return ok;
}

#else /* !_WIN32 */

/* noctty runs on Windows only and its row says so: this is never reached. */
int osrm_noctty(void) { return 0; }

#endif /* _WIN32 */
