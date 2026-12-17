/* modules/fastfetch.c -- fastfetch: install the package, then paint the one
 * config.jsonc it reads.
 *
 * ONE FUNCTION, and almost all of it shared, which is the point of the layout
 * rule (modules/<name>.c, never modules/<os>/<name>.c): the package comes from
 * osr_pkg_install_step whichever map is answering, the theme layer from
 * osr_install_theme_layer whichever resolver is behind it, and the only #ifdef
 * in the file is the one place the two systems genuinely disagree.
 *
 * The module is short because the program is: the package is whatever the
 * platform's map resolves `fastfetch` to (a bare passthrough on
 * arch/fedora/void/alpine/gentoo, the official prebuilt .deb on Debian/Ubuntu
 * where it is packaged only on very recent releases, scoop's package on
 * Windows), and fastfetch reads exactly ONE config file, so the theme owns the
 * whole installed file -- it is nothing but presentation (section 5).
 *
 * WHERE THEY DIFFER is the fallback when the current theme ships no version of
 * that file. POSIX installs the dotfiles base file. Windows leaves fastfetch's
 * own built-in default and warns, because the dotfiles tree it reads has no
 * base config.jsonc to fall back TO, only the .tmpl every theme is rendered
 * from. That is a difference in what exists, not a difference of opinion,
 * which is why it is the one thing the compiler picks between.
 *
 * https://github.com/fastfetch-cli/fastfetch
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_fastfetch(void) {
    static const char *const pkgs[] = { "fastfetch", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing fastfetch", pkgs);

    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/fastfetch/config.jsonc",
              (const char *)NULL);

    if (!osr_install_theme_layer("fastfetch", "config.jsonc", str_text(&dst))) {
#ifndef _WIN32
        (void)osr_install_dotfile("fastfetch/config.jsonc",
                                  ".config/fastfetch/config.jsonc");
#else
        osr_warnf("fastfetch: theme '%s' renders no config.jsonc; leaving "
                  "fastfetch's own default",
                  osr_mod_theme());
#endif
    }
    str_free(&dst);
    return ok;
}
