/* modules/rofi.c -- rofi launcher, the X11 replacement for wofi (i3-sugg §2).
 * Also the app switcher and the logout menu, so it replaces wleave/wlogout
 * too - a rofi-modi script, not another package.
 *
 * Config split (§5): config.rasi + the launcher/powermenu layouts are
 * dotfiles-owned; colors.rasi is rice-owned and `@import`ed by both, so a rice
 * switch recolors every rofi surface at once.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/gnome.h"

#include <stddef.h>

OSR_MODULE("rofi", rofi, OSR_POSIX, THEMABLE)

/* bind_gnome_launcher -- Super+R on a GNOME session runs rofi, taking the
 * chord from GNOME Shell and from wofi. Last launcher module installed owns
 * Super+R; wofi does the same to rofi. */
static void bind_gnome_launcher(void) {
    /* rofi is the fastest launcher that opens under mutter (~100ms to a
     * window, against wofi's ~360ms without icons). Its Wayland backend wants
     * wlr-layer-shell, which mutter lacks ("Rofi on wayland requires support
     * for the layer shell protocol"), so the chord unsets WAYLAND_DISPLAY and
     * rofi takes the X11 path through XWayland.
     *
     * -normal-window: rofi's default X11 window is override-redirect, typed
     * on only through an XGrabKeyboard that covers XWayland, not the
     * compositor, so with a native Wayland client focused every keystroke
     * lands in the window behind rofi. As a normal window mutter focuses it,
     * and rofi still maps it undecorated and centred.
     *
     * wofi's shortcut is removed, not unbound: two custom shortcuts on one
     * chord is a state GNOME resolves arbitrarily. */
    osr_info("rofi unbind Super+R from GNOME Shell");
    (void)osr_gnome_unkeybind("wofi");
    (void)osr_gnome_free_binding("<Super>r");
    osr_info("rofi Super+R shortcut");
    (void)osr_gnome_keybind(
        "rofi", "Application Launcher", "<Super>r",
        "sh -c 'pkill rofi || env -u WAYLAND_DISPLAY rofi -normal-window -show drun'");
}

int osrm_rofi(void) {
    /* rofi alone. The rofi-emoji and rofi-calc plugins are 1.7-ABI and are in
     * no repo that ships rofi 2.x; emoji is rofimoji's job (modules/fcitx5.c)
     * and nothing here ever asked for calc. */
    static const char *const pkgs[] = { "rofi", NULL };
    static const char *const files[] = { "config.rasi", "launcher.rasi",
                                         "powermenu.rasi", NULL };
    Str dir, src, dst;
    size_t i;
    int ok;

    ok = osr_pkg_install_step("Installing rofi", pkgs);

    str_initv(&dir, &src, &dst, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/rofi", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir)) && ok;

    /* The layouts are the dotfiles' unless this rice ships its own: a value
     * set in colors.rasi loses to the same property in a layout's own blocks
     * (rofi has no cascade past @import), so a rice that wants a different
     * border-radius or other structural value has to ship a whole layout. */
    for (i = 0; files[i] != NULL; i++) {
        str_reset(&src);
        str_setz(&dst, str_text(&dir), "/", files[i], (const char *)NULL);
        if (osr_install_theme_layer("rofi", files[i], str_text(&dst))) continue;
        str_addzz(&src, osr_mod_dotfiles(), "/rofi/", files[i],
                  (const char *)NULL);
        if (file_exists(str_text(&src)))
            ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
    }
    str_setz(&dst, str_text(&dir), "/colors.rasi", (const char *)NULL);
    (void)osr_install_theme_layer("rofi", "colors.rasi", str_text(&dst));

    if (osr_gnome_is_session()) bind_gnome_launcher();

    str_freev(&dir, &src, &dst, (Str *)NULL);
    return ok;
}
