/* modules/xdg.c -- the XDG layer: portals, user dirs, MIME, desktop entries
 * (i3-sugg §3.2 + §3.4). This is the module that decides whether "apps just
 * work" or fail in ways nobody connects back to the WM:
 *
 * no portal               Flatpak/Chromium/Electron file dialogs are blank
 * no XDG_CURRENT_DESKTOP  the portal cannot pick a backend at all
 * no xdg-user-dirs        browsers have no ~/Downloads to save into
 * no shared-mime-info     every file is application/octet-stream
 * no desktop-file-utils   "Open With" is empty
 *
 * XDG_CURRENT_DESKTOP=i3 is exported by the xprofile layer (modules/xorg.c).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>

int osrm_xdg(void) {
    static const char *const pkgs[] = {
        "xdg-desktop-portal", "xdg-desktop-portal-gtk", "xdg-utils",
        "xdg-user-dirs",      "xdg-user-dirs-gtk",      "shared-mime-info",
        "desktop-file-utils", "hicolor-icon-theme",     NULL
    };
    /* A bare WM has no portal implementation of its own, so the GTK one is
     * named explicitly: without this the Settings portal has no backend and
     * every app falls back to its own idea of the colour scheme. */
    static const char portals[] = "[preferred]\n"
                                  "default=gtk\n"
                                  "org.freedesktop.impl.portal.Settings=gtk\n";
    Str dir, dst, src;
    char *argv[4];
    int ok;

    ok = osr_pkg_install_step("Installing XDG portals + basics", pkgs);

    str_initv(&dir, &dst, &src, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/xdg-desktop-portal",
              (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir)) && ok;
    str_addzz(&dst, str_text(&dir), "/i3-portals.conf", (const char *)NULL);
    ok = osr_write_user(str_text(&dst), portals) && ok;

    argv[0] = (char *)"xdg-user-dirs-update";
    argv[1] = NULL;
    (void)osr_run_step_user("Creating XDG user dirs", argv);

    /* Both caches are best-effort: a distro that regenerates them from a
     * package hook has nothing for these to do. */
    if (osr_have_cmd("update-mime-database")) {
        argv[0] = (char *)"update-mime-database";
        argv[1] = (char *)"/usr/share/mime";
        argv[2] = NULL;
        (void)osr_run_root_quiet(argv);
    }
    if (osr_have_cmd("update-desktop-database")) {
        argv[0] = (char *)"update-desktop-database";
        argv[1] = (char *)"/usr/share/applications";
        argv[2] = NULL;
        (void)osr_run_root_quiet(argv);
    }
    /* Seeded, not owned: which app opens what is the user's to change, and
     * rewriting it on every rice switch would be obnoxious. */
    str_addzz(&src, osr_mod_dotfiles(), "/xdg/mimeapps.list",
              (const char *)NULL);
    str_setz(&dst, osr_mod_home(), "/.config/mimeapps.list",
             (const char *)NULL);
    if (file_exists(str_text(&src)))
        ok = osr_seed_once(str_text(&src), str_text(&dst)) && ok;

    str_freev(&dir, &dst, &src, (Str *)NULL);
    return ok;
}
