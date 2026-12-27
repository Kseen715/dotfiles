/* modules/oh-my-posh.c -- oh-my-posh: package, the Nerd Font its glyphs need,
 * and its theme-owned prompt definition. Windows only.
 *
 * It is not the active prompt: Starship is, and this module runs
 * modules/starship.c, because the pwsh profile wires the prompt up with
 * `starship init powershell`. oh-my-posh stays installed as a fallback with
 * its own theme file still painted (see the commented init line in
 * PowerShell7-profile).
 *
 * The theme file is a literal file, never rendered, and falls back to the
 * 'osr-rice' theme's copy when the requested theme ships none: osr-rice is the
 * only prompt defined, and a theme without one wants that rather than none.
 *
 * It lands in ~/.config/oh-my-posh, not in oh-my-posh's own themes directory:
 * winget installs an MSIX package, whose files nobody can write.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/fonts.h"
#include "../lib/render.h"

#include <stddef.h>

OSR_MODULE("oh-my-posh", oh_my_posh, OSR_WINDOWS, THEMABLE)
/* The engine the prompt actually runs on. */
OSR_NEED("module", "==", "starship", NEED_WARN)

#ifdef _WIN32

/* install_fallback -- install the osr-rice theme's prompt at dst for a theme
 * that ships none. 0, with a warning, when osr-rice has none either. */
static int install_fallback(const char *theme_file, const char *dst) {
    Str src;
    int ok = 0;

    str_init(&src);
    str_addzz(&src, osr_mod_root(), "/themes/osr-rice/config/oh-my-posh/",
              theme_file, (const char *)NULL);
    if (file_exists(str_text(&src))) {
        osr_warnf("oh-my-posh: theme '%s' ships no prompt; using 'osr-rice', "
                  "the only one defined so far",
                  osr_mod_theme());
        ok = osr_install_file(str_text(&src), dst);
    } else {
        osr_warnf("oh-my-posh: no prompt to install -- theme '%s' ships none "
                  "and themes/osr-rice/config/oh-my-posh/ has none either",
                  osr_mod_theme());
    }
    str_free(&src);
    return ok;
}

int osrm_oh_my_posh(void) {
    static const char *const pkgs[] = { "oh-my-posh", NULL };
    static const char *const theme_file = "M365Princess++.omp.json";
    Str dst, src;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing oh-my-posh", pkgs);
    ok = osr_step_nerd_font() && ok;

    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/oh-my-posh/", theme_file,
              (const char *)NULL);

    str_init(&src);
    if (osr_theme_source(&src, "oh-my-posh", theme_file, &is_temp)) {
        ok = osr_install_file(str_text(&src), str_text(&dst)) && ok;
        if (is_temp) remove(str_text(&src));
        osr_successf("oh-my-posh: themed as '%s' -> %s", osr_mod_theme(),
                     str_text(&dst));
    } else {
        ok = install_fallback(theme_file, str_text(&dst)) && ok;
    }

    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}

#else /* !_WIN32 */

/* Nothing on POSIX initializes oh-my-posh: the zsh prompt is Starship's,
 * wired up by the theme-owned 90-theme.zsh. */
int osrm_oh_my_posh(void) { return 0; }

#endif /* _WIN32 */
