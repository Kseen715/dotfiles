/* modules/gnome-panel.c -- turn the GNOME top bar into a waybar/polybar-class
 * status bar: system metrics, a clock with seconds, and weather.
 *
 * A tiling rice writes its own bar (waybar, polybar). In GNOME the panel is
 * the Shell itself, and only a Shell extension adds to it, so the three things
 * a bar shows come from three places, none a config this repo can own:
 *
 *   metrics   Astra Monitor: CPU, load, temperature (lm_sensors/hwmon), GPU,
 *             RAM, swap, disk and network in one extension, configured in its
 *             own prefs dialog.
 *   weather   SimpleWeather, the maintained successor to the retired
 *             OpenWeather Refined.
 *   clock     org.gnome.desktop.interface: seconds, weekday and date are plain
 *             gsettings keys, so no extension is installed for them.
 *
 * lm_sensors feeds the temperature readings and libgtop the "top processes"
 * lists; both are optional to the extension, hence the non-fatal install.
 *
 * GNOME only, and silently inert elsewhere: an extension with no Shell to load
 * it, or keys in a database nothing reads, would look like success. Extensions
 * load on the next session: log out (Wayland) or Alt+F2 r (X11).
 *
 * C89 + POSIX.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/gnome.h"
#include "../lib/render.h"

#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

OSR_MODULE("gnome-panel", gnome_panel, OSR_POSIX, THEMABLE)
/* Extensions of the GNOME Shell. */
OSR_NEED("desktop", "==", "gnome", NEED_SKIP)

#define AM_UUID "monitor@astraext.github.io"
#define SW_UUID "simple-weather@romanlefler.com"

#define AM_PATH "/org/gnome/shell/extensions/astra-monitor/"
#define SW_PATH "/org/gnome/shell/extensions/simple-weather/"

#define IFACE "org.gnome.desktop.interface"

/* The clock detail a status bar is expected to carry: GNOME's default
 * "Sep 1 14:32" has no seconds. */
static const char *const CLOCK_KEYS[] = { "clock-show-seconds",
                                          "clock-show-weekday",
                                          "clock-show-date", NULL };

/* clock_detail -- osr_step's thunk: turn on every CLOCK_KEYS key, as
 * OSR_USER. 0 when any gsettings set failed. */
static int clock_detail(void *ctx) {
    char *argv[6];
    size_t i;
    int ok = 1;

    (void)ctx;
    for (i = 0; CLOCK_KEYS[i] != NULL; i++) {
        argv[0] = (char *)osr_gsettings();
        argv[1] = (char *)"set";
        argv[2] = (char *)IFACE;
        argv[3] = (char *)CLOCK_KEYS[i];
        argv[4] = (char *)"true";
        argv[5] = NULL;
        if (osr_run_user(argv) != 0) ok = 0;
    }
    return ok;
}

/* load_layout -- `dconf load` the dump name into schema_path, so the panel
 * comes up laid out: the theme's rendering (astra-monitor.dconf.tmpl paints
 * the graphs in the palette, §6b), else the dotfiles copy. Best effort (§9):
 * without a session bus (ssh, a TTY) the extension keeps its defaults. 0,
 * with a warning, when it could not. */
static int load_layout(const char *name, const char *schema_path) {
    Str src;
    char *argv[4];
    int is_temp = 0, fd, ok = 1;

    str_init(&src);
    if (!osr_theme_source(&src, "gnome-panel", name, &is_temp)) {
        str_addzz(&src, osr_mod_dotfiles(), "/gnome-panel/", name,
                  (const char *)NULL);
    }
    fd = open(str_text(&src), O_RDONLY);
    if (fd < 0) {
        osr_warnf("no panel layout at %s - leaving extension defaults",
                  str_text(&src));
        ok = 0;
    } else {
        argv[0] = (char *)"dconf";
        argv[1] = (char *)"load";
        argv[2] = (char *)schema_path;
        argv[3] = NULL;
        if (osr_run_user_quiet_in(argv, fd) != 0) {
            osr_warnf("could not load %s - the extension keeps its defaults",
                      name);
            ok = 0;
        }
        close(fd);
    }
    if (is_temp) (void)unlink(str_text(&src));
    str_free(&src);
    return ok;
}

/* ext_present -- is extension uuid unpacked in the user's home? A theme pass
 * asks rather than installs: a download failing for this Shell major would
 * fail the layer and leave the panel in the old palette. */
static int ext_present(const char *uuid) {
    Str path;
    int there;

    str_init(&path);
    str_addzz(&path, osr_home(), "/.local/share/gnome-shell/extensions/", uuid,
              (const char *)NULL);
    there = dir_exists(str_text(&path));
    str_free(&path);
    return there;
}

/* panel_extension -- install extension uuid (a theme pass only looks for an
 * unpacked one) and load its layout from dump. 0 when the install failed. */
static int panel_extension(const char *desc, const char *uuid, const char *dump,
                           const char *schema_path) {
    int there = osr_theme_only() ? ext_present(uuid)
                                 : osr_gnome_extension_install(desc, uuid);

    if (there) (void)load_layout(dump, schema_path);
    return there || osr_theme_only();
}

int osrm_gnome_panel(void) {
    static const char *const sensors[] = { "lm_sensors", "libgtop", "dconf",
                                           NULL };
    int ok = 1;

    /* For the theme pass, which lib/needs.c does not guard. */
    if (!osr_gnome_is_session()) return 1;

    if (!osr_theme_only()) {
        /* Optional to the extension: it degrades to fewer sensors rather than
         * failing, so a distro missing either name must not fail the module. */
        (void)osr_pkg_install_step_try("Installing panel sensor libraries",
                                       sensors);

        /* The clock first: it needs no network and no Shell restart, so it
         * lands even when extensions.gnome.org is unreachable. */
        ok = osr_step("Showing seconds, weekday and date in the clock",
                      clock_detail, NULL);
    }

    ok = panel_extension("Installing Astra Monitor", AM_UUID,
                         "astra-monitor.dconf", AM_PATH)
         && ok;
    ok = panel_extension("Installing SimpleWeather", SW_UUID,
                         "simple-weather.dconf", SW_PATH)
         && ok;

    if (!osr_theme_only())
        osr_infof(
            "  panel modules load on the next session -- log out and back "
            "in (Wayland) or Alt+F2 r (X11)");
    return ok;
}
