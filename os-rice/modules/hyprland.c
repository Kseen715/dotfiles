/* modules/hyprland.c -- the Hyprland compositor and its session wiring. Its
 * config is theme-owned (§5/§6) and installed as the riced account; the
 * wayland-session entries land in a system path, so they are copied as root.
 * A DE-runtime module: it installs in a container, but only a real GPU and
 * display exercise it (§9).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("hyprland", hyprland, OSR_POSIX, THEMABLE)
OSR_NEED("gpu", "==", "present", NEED_WARN)
OSR_NEED("session", "==", "wayland", NEED_HINT)

#define SESSIONS_DIR "/usr/share/wayland-sessions"

/* make_dirs -- the session's own config dir plus the three the autostart
 * scripts and screenshot bindings write into, in one mkdir. */
static int make_dirs(void) {
    static const char *const dirs[] = { "/.config/hypr", "/Downloads",
                                        "/Pictures", "/.local/share", NULL };
    Str paths[4];
    const char *made[5];
    size_t i;
    int ok;

    for (i = 0; i < 4; i++) {
        str_init(&paths[i]);
        str_addzz(&paths[i], osr_mod_home(), dirs[i], (const char *)NULL);
        made[i] = str_text(&paths[i]);
    }
    made[4] = NULL;
    ok = osr_mkdir_p_all(made);
    for (i = 0; i < 4; i++) str_free(&paths[i]);
    return ok;
}

/* install_hypr -- the theme's hyprland.conf and its autostart scripts. */
static int install_hypr(void) {
    /* Every autostart script hyprland.conf's exec-once lines reference. Each
     * script guards on its own binary, so installing one whose module was not
     * selected is inert. (start-cliphist-store.sh is cliphist's, installed
     * there so `osr module cliphist` alone still lands it.) */
    static const char *const autostart[] = {
        "start-audio", "start-amnezia-vpn-client",
        "start-mako",  "start-easyeffects",
        "start-top",   "start-wleave",
        NULL
    };
    Str src, dst;
    size_t i;
    int ok = 1;

    /* hyprland.conf exports `env = WALLPAPER_PATH,{{WALLPAPER_PATH}}` for the
     * session; the placeholder resolves to the same installed file hyprpaper
     * and gtklock paint. */
    str_initv(&src, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_theme_dir(), "/config/hypr/hyprland.conf",
              (const char *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/hypr/hyprland.conf",
              (const char *)NULL);
    if (file_exists(str_text(&src)))
        ok = osr_install_wallpaper_layer(str_text(&src), str_text(&dst)) && ok;

    for (i = 0; autostart[i] != NULL; i++) {
        str_setz(&src, osr_mod_theme_dir(), "/config/hypr/", autostart[i],
                 ".sh", (const char *)NULL);
        str_setz(&dst, osr_mod_home(), "/.config/hypr/", autostart[i], ".sh",
                 (const char *)NULL);
        if (!file_exists(str_text(&src))) continue;
        ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
        (void)osr_chmod("+x", dst.p, 0);
    }
    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}

/* install_session -- the theme's <name>.desktop and its start-<name>.sh
 * launcher, into the system path the display manager reads. The launcher
 * stays root-owned and world-executable (0755): SDDM only needs to run it,
 * never to own it. */
static void install_session(const char *name) {
    Str src, dst;

    str_initv(&src, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_theme_dir(), "/config/wayland-sessions/", name,
              ".desktop", (const char *)NULL);
    if (file_exists(str_text(&src))) {
        (void)osr_mkdir_p_root(SESSIONS_DIR);
        str_addzz(&dst, SESSIONS_DIR "/", name, ".desktop", (const char *)NULL);
        (void)osr_cp(str_text(&src), str_text(&dst), 1);
        str_setz(&src, osr_mod_theme_dir(), "/config/wayland-sessions/start-",
                 name, ".sh", (const char *)NULL);
        str_setz(&dst, SESSIONS_DIR "/start-", name, ".sh", (const char *)NULL);
        (void)osr_cp(str_text(&src), str_text(&dst), 1);
        (void)osr_chmod("0755", str_text(&dst), 1);
    }
    str_freev(&src, &dst, (Str *)NULL);
}

int osrm_hyprland(void) {
    static const char *const pkgs[] = { "hyprland",
                                        "hyprshot",
                                        "xdg-desktop-portal-hyprland",
                                        "hyprland-qt-support",
                                        "hypridle",
                                        "hyprutils",
                                        "aquamarine",
                                        "hyprgraphics",
                                        "hyprland-qtutils",
                                        "hyprpolkitagent",
                                        "qt6ct",
                                        "pop-gtk-theme",
                                        NULL };
    int ok;

    ok = osr_pkg_install_step("Installing Hyprland", pkgs);
    ok = make_dirs() && ok;
    if (*osr_mod_theme_dir() == '\0') return ok;

    ok = install_hypr() && ok;
    ok = osr_install_theme_file("qt6ct/qt6ct.conf") && ok;

    install_session("hyprland");
    /* A second session entry for a VMware guest: the launcher adds the software
     * renderer and cursor workarounds Hyprland needs without a real GPU.
     * Offered ALONGSIDE the normal entry rather than replacing it, so the
     * greeter still lists both (§9: a VM-only path, verified on hardware). */
    if (strcmp(env_str("OSR_VIRT", "none"), "vmware") == 0)
        install_session("hyprland-vmware");
    return ok;
}
