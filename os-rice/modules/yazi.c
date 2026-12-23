/* modules/yazi.c -- Yazi file manager + layered config. POSIX,
 * distro-agnostic. Config split by ownership (§5):
 *
 *   yazi.toml             dotfiles-owned (10): keymaps, manager settings
 *   package.toml          dotfiles-owned (10): the declared plugin/flavor set
 *   flavors/<theme>.yazi  theme-rendered (§6b): flavor.toml and the
 *                         tmtheme.xml that colors file previews
 *   theme.toml            theme-owned (90): selects the flavor, swapped on a
 *                         switch (§6); the dotfiles default when a theme
 *                         ships none
 *
 * Yazi's adapter ladder is kitty graphics -> iTerm2 inline images -> sixel ->
 * Ueberzug++ -> chafa (unicode half-blocks). Which one it reaches is decided by
 * the SESSION, not by what is installed (yazi-adapter/src/drivers/drivers.rs):
 * on X11 yazi returns the Ueberzug++ driver UNCONDITIONALLY, and on Wayland it
 * does the same under sway/Hyprland/niri/Wayfire. chafa is reached only with no
 * graphical session (SSH, tmux on a server) or on a compositor yazi does not
 * support, so chafa is the headless safety net and Ueberzug++ is what makes
 * previews work on a desktop.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("yazi", yazi, OSR_POSIX, THEMABLE)

/* build_chafa -- the one builder this module calls by name rather than through
 * a pkgmap row. The rows route the releases known to be behind straight to
 * provide_chafa; this catches the rest: a box that ALREADY had an old distro
 * chafa (which satisfies the package install's presence probe and would never
 * be replaced), an EOL release, or an admin-pinned package. */
static int build_chafa(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_chafa");
}

/* needs_ueberzug -- Drivers::matches() in yazi, in its order, so the install
 * decision matches what yazi will actually pick at runtime. False on a headless
 * box (container, SSH, the test matrix), where nothing routes to Ueberzug++ and
 * chafa is the adapter, so no desktop-only build happens there. */
static int needs_ueberzug(void) {
    /* The four compositors yazi's Ueberzug::supported_compositor() accepts. */
    int wl = env_is_set("NIRI_SOCKET") || env_is_set("SWAYSOCK")
             || env_is_set("HYPRLAND_INSTANCE_SIGNATURE")
             || env_is_set("WAYFIRE_SOCKET");
    const char *type = env_str("XDG_SESSION_TYPE", "");

    if (strcmp(type, "x11") == 0) return 1;
    if (strcmp(type, "wayland") == 0) return wl;
    if (env_is_set("WAYLAND_DISPLAY")) return wl;
    return env_is_set("DISPLAY");
}

/* install_flavor -- render the theme's flavor directory,
 * ~/.config/yazi/flavors/<theme>.yazi. Nothing without a theme. */
static void install_flavor(void) {
    static const char *const files[] = { "flavor.toml", "tmtheme.xml", NULL };
    Str dir, dst;
    size_t i;

    if (*osr_mod_theme() == '\0') return;
    str_initv(&dir, &dst, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/yazi/flavors/", osr_mod_theme(),
              ".yazi", (const char *)NULL);
    (void)osr_mkdir_p(str_text(&dir));
    for (i = 0; files[i] != NULL; i++) {
        str_setz(&dst, str_text(&dir), "/", files[i], (const char *)NULL);
        (void)osr_install_theme_layer("yazi", files[i], str_text(&dst));
    }
    str_freev(&dir, &dst, (Str *)NULL);
}

int osrm_yazi(void) {
    static const char *const pkgs[] = { "yazi", "chafa", NULL };
    static const char *const ueberzug[] = { "ueberzugpp", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing Yazi", pkgs);
    if (!osr_chafa_ok())
        ok = osr_step("Building chafa >= " OSR_CHAFA_MIN
                      " (yazi image previews)",
                      build_chafa, NULL)
             && ok;

    /* Ueberzug++ draws real pixels in a terminal with no graphics protocol of
     * its own, which is the entire reason an image preview works under
     * Alacritty on X11. Arch/Gentoo package it; everywhere else pkgmap routes
     * to provide_ueberzugpp. */
    if (needs_ueberzug())
        ok = osr_pkg_install_step("Installing Ueberzug++ (yazi image previews)",
                                  ueberzug)
             && ok;

    ok = osr_install_dotfile("yazi/yazi.toml", ".config/yazi/yazi.toml") && ok;
    ok = osr_install_dotfile("yazi/package.toml", ".config/yazi/package.toml")
         && ok;

    install_flavor();
    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/yazi/theme.toml",
              (const char *)NULL);
    if (!osr_install_theme_layer("yazi", "theme.toml", str_text(&dst)))
        ok = osr_install_dotfile("yazi/theme.toml", ".config/yazi/theme.toml")
             && ok;
    str_free(&dst);
    return ok;
}
