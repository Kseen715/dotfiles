/* modules/cliphist.c -- cliphist clipboard history + wofi image preview helper.
 * ripgrep backs the search; the wofi image thumbnailer is a small upstream
 * script fetched to /usr/local/bin. go is a build prerequisite for
 * cliphist-wofi-img, installed on demand (§4 makes manifest order the
 * dependency graph, but this module does not rely on it).
 *
 * GNOME/Wayland: autostarts the cliphist store daemon via ~/.config/autostart
 * and registers a Super+V (Win+V) custom shortcut to open wofi clip history.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/fetch.h"
#include "../lib/gnome.h"

#include <stddef.h>
#include <unistd.h>

OSR_MODULE("cliphist", cliphist, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

#define WOFI_IMG_URL \
    "https://raw.githubusercontent.com/sentriz/cliphist/refs/heads/master/contrib/cliphist-wofi-img"
#define SUPER_V_COMMAND "sh -c 'cliphist-wofi-img | wl-copy'"

/* The autostart entry: the cliphist store daemon watches both the text and the
 * image clipboard, which is two `wl-paste --watch` processes and therefore a
 * shell rather than a bare Exec. */
static const char *const AUTOSTART_DESKTOP =
    "[Desktop Entry]\n"
    "Type=Application\n"
    "Name=Cliphist Store\n"
    "Comment=Wayland clipboard history daemon\n"
    "Exec=sh -c 'wl-paste --type text --watch cliphist store & wl-paste --type image --watch cliphist store & wait'\n"
    "X-GNOME-Autostart-enabled=true\n"
    "NoDisplay=true\n";

/* install_wofi_img -- cliphist-wofi-img through `go install` (installing go
 * when it is missing), and upstream's shim of the same name into
 * /usr/local/bin unless one is there. Not on a theme pass: nothing here is
 * themed, and a go build without go would fail the whole layer. */
static int install_wofi_img(void) {
    static const char *const go_pkg[] = { "go", NULL };
    Str tmp;
    char *argv[6];
    int ok;

    if (osr_theme_only()) return 1;
    if (!osr_have_cmd("go")) (void)osr_pkg_install(go_pkg);
    argv[0] = (char *)"go";
    argv[1] = (char *)"install";
    argv[2] = (char *)"github.com/pdf/cliphist-wofi-img@latest";
    argv[3] = NULL;
    ok = osr_run_step_user("Installing cliphist-wofi-img (go)", argv);

    if (file_is_exec("/usr/local/bin/cliphist-wofi-img")) return ok;
    str_init(&tmp);
    if (osr_tmp_file(&tmp, "cliphist-wofi-img", "")
        && osr_fetch_download(WOFI_IMG_URL, str_text(&tmp), 0)) {
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0755";
        argv[3] = tmp.p;
        argv[4] = (char *)"/usr/local/bin/cliphist-wofi-img";
        argv[5] = NULL;
        (void)osr_run_root(argv);
    } else {
        osr_warn("failed to fetch cliphist-wofi-img shim - skipping");
    }
    (void)unlink(str_text(&tmp));
    str_free(&tmp);
    return ok;
}

/* gnome_super_v -- in a GNOME session, autostart the store daemon (GNOME has
 * no exec-once) and bind Super+V to the history picker. Returns 0 when the
 * autostart entry could not be written. */
static int gnome_super_v(void) {
    Str autostart, entry;
    char *argv[4];
    int ok;

    str_initv(&autostart, &entry, (Str *)NULL);
    str_addzz(&autostart, osr_mod_home(), "/.config/autostart",
              (const char *)NULL);
    argv[0] = (char *)"mkdir";
    argv[1] = (char *)"-p";
    argv[2] = autostart.p;
    argv[3] = NULL;
    ok = osr_run_step_user("cliphist GNOME autostart", argv);
    str_addzz(&entry, str_text(&autostart), "/cliphist-store.desktop",
              (const char *)NULL);
    if (!file_exists(str_text(&entry)))
        ok = osr_write_user(str_text(&entry), AUTOSTART_DESKTOP) && ok;
    str_freev(&autostart, &entry, (Str *)NULL);

    /* Super+V is stock GNOME's message-tray toggle, and a Shell binding wins
     * over a custom one. The command needs sh -c: GNOME runs no shell, and
     * the picker prints the chosen entry for wl-copy to take. */
    osr_info("cliphist unbind Super+V from GNOME Shell");
    (void)osr_gnome_free_binding("<Super>v");
    osr_info("cliphist Super+V shortcut");
    (void)osr_gnome_keybind("cliphist", "Clipboard History", "<Super>v",
                            SUPER_V_COMMAND);
    /* Before the sh -c, the pipe reached the picker as an argument. */
    (void)osr_gnome_keybind_upgrade("cliphist", "cliphist-wofi-img | wl-copy",
                                    SUPER_V_COMMAND);
    return ok;
}

int osrm_cliphist(void) {
    static const char *const pkgs[] = { "cliphist", "ripgrep", "wofi",
                                        "wl-clipboard", NULL };
    Str src, dst;
    int ok;

    ok = osr_pkg_install_step("Installing cliphist", pkgs);

    /* Hyprland starts the store daemon from the theme's script. */
    str_initv(&src, &dst, (Str *)NULL);
    if (*osr_mod_theme_dir() != '\0') {
        str_addzz(&src, osr_mod_theme_dir(),
                  "/config/hypr/start-cliphist-store.sh", (const char *)NULL);
        if (file_exists(str_text(&src))) {
            str_addzz(&dst, osr_mod_home(),
                      "/.config/hypr/start-cliphist-store.sh",
                      (const char *)NULL);
            ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
            (void)osr_chmod("+x", dst.p, 0);
        }
    }

    ok = install_wofi_img() && ok;
    str_setz(&dst, osr_mod_home(), "/.cache/cliphist/thumbs",
             (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dst)) && ok;

    if (osr_gnome_is_session()) ok = gnome_super_v() && ok;
    if (*osr_mod_theme_dir() != '\0') ok = osr_apply_config("wofi") && ok;

    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}
