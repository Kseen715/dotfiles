/* modules/telegram.c -- Telegram Desktop from the vendor tarball
 * (telegram.org/desktop), plus the theme palette.
 *
 * The tarball and not the distro package: the packaged builds lag, and Telegram
 * ships its own updater that keeps the unpacked tree current on its own (which
 * is why provide_telegram leaves the tree user-owned). webkit2gtk is the system
 * runtime its in-app browser view uses and is still a native package.
 *
 * provide_telegram is called directly rather than through a telegram package:
 * the source: provider's probe is presence-based (§4), so a rice would install
 * it once and never update it, while the builder compares versions, which
 * makes `osr module telegram` the repair path. Telegram paints its own
 * widgets, so the GTK and Qt layers do nothing to it: its only theming input
 * is a .tdesktop-palette (§6b, telegram's *.tmpl).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("telegram", telegram, OSR_POSIX, THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.28", NEED_FAIL)

/* build_telegram -- the osr_step body: run the provide_telegram builder. */
static int build_telegram(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_telegram");
}

int osrm_telegram(void) {
    static const char *const webview[] = { "webkit2gtk-4.1", NULL };
    Str dir, dst;
    int ok;

    ok = osr_step("Installing Telegram", build_telegram, NULL);
    ok =
        osr_pkg_install_step("Installing the Telegram webview runtime", webview)
        && ok;

    str_initv(&dir, &dst, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.local/share/TelegramDesktop",
              (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir)) && ok;
    str_addzz(&dst, str_text(&dir), "/os-rice.tdesktop-palette",
              (const char *)NULL);

    if (osr_install_theme_layer("telegram", "os-rice.tdesktop-palette",
                                str_text(&dst))) {
        /* Only the app can select a theme (the choice lives in the encrypted
         * tdata blob, and a path on the command line means "send this file"),
         * but only once: Telegram watches a theme applied from a file and
         * reapplies it when the file changes, so later themes go live. */
        osr_infof("Telegram theme written to %s", str_text(&dst));
        osr_info(
            "apply it once inside Telegram: Settings > Chat Settings > Choose "
            "from file, and pick that file (or send it to Saved Messages, "
            "click it, 'Apply This Theme')");
        osr_info(
            "after that Telegram watches the file - every later 'osr theme' "
            "re-themes it live");
    }
    str_freev(&dir, &dst, (Str *)NULL);
    return ok;
}
