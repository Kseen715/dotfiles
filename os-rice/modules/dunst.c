/* modules/dunst.c -- dunst notification daemon, the X11 replacement for mako
 * (i3-sugg §2). Config split (§5) uses dunst's own drop-in dir: the base
 * dunstrc is dotfiles-owned (geometry, behaviour, mouse actions) and the rice
 * drops ~/.config/dunst/dunstrc.d/90-theme.conf on top (colors, font, frame),
 * which dunst merges in lexical order after the main file.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("dunst", dunst, OSR_POSIX, THEMABLE)

int osrm_dunst(void) {
    static const char *const pkgs[] = { "dunst", "libnotify", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing dunst", pkgs);

    ok = osr_install_dotfile("dunst/dunstrc", ".config/dunst/dunstrc") && ok;
    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/dunst/dunstrc.d/90-theme.conf",
              (const char *)NULL);
    (void)osr_install_theme_layer("dunst", "90-theme.conf", str_text(&dst));
    str_free(&dst);
    return ok;
}
