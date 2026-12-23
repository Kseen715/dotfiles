/* modules/qbittorrent.c -- qBittorrent.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("qbittorrent", qbittorrent, OSR_POSIX, NOT_THEMABLE)

int osrm_qbittorrent(void) {
    static const char *const pkgs[] = { "qbittorrent", NULL };
    Str dir;
    int ok;

    ok = osr_pkg_install_step("Installing qBittorrent", pkgs);
    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/.config/qBittorrent", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir)) && ok;
    str_free(&dir);
    return ok;
}
