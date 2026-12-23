/* modules/fastfetch.c -- fastfetch: install the package, then paint the one
 * config.jsonc it reads. One file on both systems.
 *
 * The package is whatever the platform's map resolves `fastfetch` to (a
 * passthrough on arch/fedora/void/alpine/gentoo, the maintainer's PPA on older
 * Ubuntu, the official .deb on older Debian, scoop's package on Windows).
 * fastfetch reads exactly one config file and it is nothing but presentation,
 * so the theme owns the whole installed file (§5).
 *
 * When the theme ships no config.jsonc, POSIX installs the dotfiles base file.
 * Windows keeps fastfetch's built-in default and warns: its dotfiles tree has
 * no base config.jsonc, only the .tmpl every theme is rendered from.
 *
 * https://github.com/fastfetch-cli/fastfetch
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

OSR_MODULE("fastfetch", fastfetch, OSR_BOTH, THEMABLE)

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
