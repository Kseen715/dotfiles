/* modules/kate.c -- Kate text editor, its dotfiles-owned katerc (§5) and the
 * theme-owned palettes (§6b).
 *
 * Kate reads the color scheme every KDE app reads, so the scheme is what stops
 * Kate being stock Breeze on a themed desktop. The Konsole scheme rides along
 * because it is the same 16 colors in the same format, and lands harmlessly
 * when Konsole is not installed.
 *
 * The text area is a SECOND theme system (KSyntaxHighlighting), independent of
 * the Qt palette: without its theme file Kate paints the chrome in the rice's
 * colors and the code in stock Breeze. katerc selects both by the same name,
 * `os-rice`: the KDE scheme's file id, the syntax theme's metadata name.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <unistd.h>

OSR_MODULE("kate", kate, OSR_POSIX, THEMABLE)

int osrm_kate(void) {
    static const char *const pkgs[] = { "kate", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing Kate", pkgs);
    ok = osr_install_dotfile("kate/katerc", ".config/katerc") && ok;

    /* The SAME colour scheme file, twice: KDE reads the palette from the
     * scheme in .local/share and the ACTIVE colours from kdeglobals, and an
     * app started outside a Plasma session only ever consults the latter. */
    str_init(&dst);
    str_setz(&dst, osr_mod_home(), "/.local/share/color-schemes/os-rice.colors",
             (const char *)NULL);
    (void)osr_install_theme_layer("kde", "color-scheme.colors", str_text(&dst));
    str_setz(&dst, osr_mod_home(), "/.config/kdeglobals", (const char *)NULL);
    (void)osr_install_theme_layer("kde", "color-scheme.colors", str_text(&dst));

    /* An earlier name for the same file; left behind it shows up as a second,
     * stale entry in KDE's scheme picker. */
    str_setz(&dst, osr_mod_home(), "/.local/share/color-schemes/osr.colors",
             (const char *)NULL);
    (void)unlink(str_text(&dst));
    str_addz(&dst, ".bak");
    (void)unlink(str_text(&dst));

    str_setz(&dst, osr_mod_home(), "/.local/share/konsole/osr.colorscheme",
             (const char *)NULL);
    (void)osr_install_theme_layer("konsole", "osr.colorscheme", str_text(&dst));
    str_setz(&dst, osr_mod_home(),
             "/.local/share/org.kde.syntax-highlighting/themes/osr.theme",
             (const char *)NULL);
    (void)osr_install_theme_layer("kate", "osr.theme", str_text(&dst));

    str_free(&dst);
    return ok;
}
