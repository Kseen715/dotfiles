/* modules/zen-browser.c -- Zen Browser: the AUR package on Arch, winget on
 * Windows, and elsewhere the upstream release tarball in /opt/zen
 * (provide_zen_browser), which updates itself. Zen has no package repo, and
 * flatpak is not used.
 *
 * Chrome colors: Zen is a Firefox fork, so it takes the same userChrome.css
 * the firefox module installs - one template, both browsers (§6b). Profiles
 * live under ~/.zen rather than ~/.mozilla/firefox; install_mozilla_layer
 * resolves either from profiles.ini.
 *
 * The colors are POSIX only.
 *
 * C89.
 */
#include "../lib/module.h"
OSR_MODULE("zen-browser", zen_browser, OSR_BOTH, THEMABLE)
OSR_NEED("arch", "==", "x86_64|aarch64|arm64", NEED_FAIL)
OSR_NEED("libc", "==", "glibc", NEED_FAIL)

#ifdef _WIN32

OSR_PACKAGES(zen_browser, "Installing Zen Browser", "zen-browser")

#else /* !_WIN32 */

#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"

#include <stddef.h>
#include <unistd.h>

int osrm_zen_browser(void) {
    static const char *const pkgs[] = { "zen-browser", NULL };
    Str css, root;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing Zen Browser", pkgs);

    str_init(&css);
    if (osr_theme_source(&css, "firefox", "userChrome.css", &is_temp)) {
        str_init(&root);
        str_addzz(&root, osr_mod_home(), "/.zen", (const char *)NULL);
        ok = osr_install_mozilla_layer(str_text(&root), "", str_text(&css))
             && ok;
        str_free(&root);
        if (is_temp) (void)unlink(str_text(&css));
    }
    str_free(&css);
    return ok;
}

#endif /* _WIN32 */
