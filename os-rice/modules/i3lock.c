/* modules/i3lock.c -- screen lock + idle, the X11 replacement for hyprlock and
 * hypridle (i3-sugg §2):
 *
 *   betterlockscreen  the lock UI: caches a blurred/dimmed copy of the
 *                     wallpaper once, so unlocking is instant instead of a 1s
 *                     blur
 *   xss-lock          binds the lock to the X screensaver AND to the logind/
 *                     elogind suspend inhibitor: `--transfer-sleep-lock` is
 *                     what makes the screen actually be locked when the lid
 *                     opens
 *   the idle timer    xidlehook when a Rust toolchain is present, xautolock
 *                     otherwise
 *
 * betterlockscreen is packaged on Void and on no Debian/Ubuntu release; apt.map
 * routes it to provide_betterlockscreen (lib/build_vendor.c), which installs
 * the upstream script. It is both the xss-lock target and the $mod+Escape
 * binding in the shipped i3 config, so it is not optional.
 *
 * xautolock counts wall-clock idle time only, so it blanks the screen ten
 * minutes into a film; xidlehook's --not-when-audio / --not-when-fullscreen
 * are the fix for i3-sugg §12 gotcha 14. xidlehook is Rust-only (cargo: on
 * xbps and apt), so it needs `rust` earlier in the manifest; without it the
 * module falls back to xautolock, and the i3 config probes for the binary at
 * session start. cargo lives in the riced account's ~/.cargo/bin, not on
 * root's PATH, so the probe is that path, not `command -v cargo`.
 *
 * The rice's betterlockscreenrc carries the colors; custom-pre.sh carries the
 * layout, because the rc has no position variables. betterlockscreen sources
 * it from prelock() and appends its `lockargs` last, the only supported way
 * to override its built-in bottom-left placement.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("i3lock", i3lock, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

/* user_x -- `test -x <path>` as the riced account, whose home root cannot
 * assume it can see. */
static int user_x(const char *path) {
    char *argv[4];
    argv[0] = (char *)"test";
    argv[1] = (char *)"-x";
    argv[2] = (char *)path;
    argv[3] = NULL;
    return osr_run_user(argv) == 0;
}

/* install_idle_timer -- xidlehook through cargo when the riced account has a
 * Rust toolchain, else xautolock. 0 when an install failed. */
static int install_idle_timer(void) {
    static const char *const deps[] = { "xidlehook-build-deps", NULL };
    static const char *const xidle[] = { "xidlehook", NULL };
    static const char *const xauto[] = { "xautolock", NULL };
    Str cargo, bin, rhs;
    int ok = 1;

    str_initv(&cargo, &bin, &rhs, (Str *)NULL);
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    str_addzz(&bin, osr_mod_home(), "/.cargo/bin/xidlehook",
              (const char *)NULL);
    if (user_x(str_text(&cargo))) {
        /* xidlehook links xcb + libpulse, so the headers have to be there
         * before cargo runs. Only xbps.map and apt.map carry the row, and an
         * unmapped name passes through unchanged: installing it would ask for
         * a package literally called `xidlehook-build-deps`. */
        osr_pkgmap_resolve(&rhs, "xidlehook-build-deps");
        if (strcmp(str_text(&rhs), "xidlehook-build-deps") != 0)
            ok = osr_pkg_install_step("Installing xidlehook build deps", deps);
        ok = osr_pkg_install_step("Installing xidlehook (idle timer)", xidle)
             && ok;
    }
    if (user_x(str_text(&bin))) {
        osr_info(
            "xidlehook installed - the idle timer honours audio/fullscreen inhibits");
    } else {
        osr_info(
            "no xidlehook (no Rust toolchain) - installing xautolock instead");
        ok = osr_pkg_install_step("Installing xautolock", xauto) && ok;
    }
    str_freev(&cargo, &bin, &rhs, (Str *)NULL);
    return ok;
}

/* cache_lock_screen -- pre-render betterlockscreen's dim/blur cache of the
 * theme's wallpaper; without it the first lock shows a blank screen for
 * seconds. Needs an X connection, so a headless run skips it and says so
 * (§9): betterlockscreen re-caches on first use anyway. */
static void cache_lock_screen(void) {
    Str wp;
    char *argv[6];

    str_init(&wp);
    osr_install_wallpaper(&wp);
    if (wp.len > 0 && *env_str("DISPLAY", "") != '\0'
        && osr_have_cmd("betterlockscreen")) {
        argv[0] = (char *)"betterlockscreen";
        argv[1] = (char *)"-u";
        argv[2] = wp.p;
        argv[3] = (char *)"--fx";
        argv[4] = (char *)"dimblur";
        argv[5] = NULL;
        if (!osr_run_step_user("Caching lock screen wallpaper", argv))
            osr_warn(
                "betterlockscreen cache failed - it will rebuild on first lock");
    } else if (wp.len > 0) {
        osr_infof(
            "no DISPLAY - skipping lock screen cache (run: betterlockscreen -u '%s')",
            str_text(&wp));
    }
    str_free(&wp);
}

int osrm_i3lock(void) {
    static const char *const pkgs[] = { "betterlockscreen", "i3lock-color",
                                        "xss-lock", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing lock screen", pkgs);
    ok = install_idle_timer() && ok;
    ok = osr_install_theme_file("betterlockscreen/betterlockscreenrc") && ok;
    ok = osr_install_theme_file("betterlockscreen/custom-pre.sh") && ok;
    cache_lock_screen();
    return ok;
}
