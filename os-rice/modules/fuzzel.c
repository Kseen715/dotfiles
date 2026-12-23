/* modules/fuzzel.c -- fuzzel application launcher + theme-owned config. The
 * fast twin of modules/wofi.c: same job, same palette, about 30 ms to a drawn
 * window where wofi takes 850 ms with icons. wofi pays GTK3's init and
 * rasterises every entry's SVG icon on each launch; fuzzel is a plain Wayland
 * client with its icons decoded in-process.
 *
 * fuzzel is a wlr-layer-shell client with no fallback: on a compositor without
 * that protocol (mutter) it prints "compositor is missing support for the
 * Wayland layer surface protocol" and exits. wofi falls back to an ordinary
 * window, so under GNOME wofi keeps Super+R and this module binds nothing.
 * fuzzel is for the wlroots rices (Hyprland); a rice naming both still gets
 * the package and the config either way.
 *
 * The package is native on every supported archive, so pkgmap needs no row.
 * The config is one file, fuzzel.ini: fuzzel has no stylesheet, and
 * config/fuzzel/fuzzel.ini.tmpl notes what of the wofi look does not carry
 * over.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("fuzzel", fuzzel, OSR_POSIX, THEMABLE)
/* Its Wayland protocols are ones mutter does not implement. */
OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_fuzzel(void) {
    static const char *const pkgs[] = { "fuzzel", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing fuzzel", pkgs);

    /* No osr_gnome_keybind: Super+R would move from wofi, which opens under
     * mutter, to a binary that exits on sight. */
    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/fuzzel/fuzzel.ini",
              (const char *)NULL);
    (void)osr_install_theme_layer("fuzzel", "fuzzel.ini", str_text(&dst));
    str_free(&dst);
    return ok;
}
