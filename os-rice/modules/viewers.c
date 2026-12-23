/* modules/viewers.c -- the small openers ~/.config/mimeapps.list points at
 * (modules/xdg.c seeds that file). Without them "Open With" names
 * applications that are not installed, which is worse than an empty menu:
 * the double-click does nothing and no error is shown.
 *
 * zathura + zathura-pdf-mupdf   PDF, keyboard-driven, themed from a plain rc
 * nsxiv                         images; reads its colors from X resources,
 *                               so modules/theming.c already themed it
 * imv                           the Wayland-capable image viewer
 * mpv                           video/audio, and what celluloid wraps
 *
 * zathura and mpv have a config file worth owning: each is a flat option
 * list with an include, so the dotfiles ship the base file and the theme
 * ships the color half as a drop-in the base includes at its bottom.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("viewers", viewers, OSR_POSIX, THEMABLE)

int osrm_viewers(void) {
    static const char *const pkgs[] = { "zathura", "zathura-pdf-mupdf",
                                        "nsxiv",   "imv",
                                        "mpv",     NULL };
    /* app, the dotfiles file, the theme drop-in, where each lands. */
    static const char *const layers[] = { "zathura",
                                          "zathura/zathurarc",
                                          "90-theme.rc",
                                          ".config/zathura/zathurarc",
                                          "/.config/zathura/90-theme.rc",
                                          "mpv",
                                          "mpv/mpv.conf",
                                          "90-theme.conf",
                                          ".config/mpv/mpv.conf",
                                          "/.config/mpv/90-theme.conf",
                                          NULL };
    Str dst;
    size_t i;
    int ok;

    ok = osr_pkg_install_step("Installing document + media viewers", pkgs);

    str_init(&dst);
    for (i = 0; layers[i] != NULL; i += 5) {
        ok = osr_install_dotfile(layers[i + 1], layers[i + 3]) && ok;
        str_setz(&dst, osr_mod_home(), layers[i + 4], (const char *)NULL);
        (void)osr_install_theme_layer(layers[i], layers[i + 2], str_text(&dst));
    }
    str_free(&dst);
    return ok;
}
