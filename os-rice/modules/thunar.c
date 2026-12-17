/* modules/thunar.c -- GTK file manager (i3-sugg §8.1). The lightest full file
 * manager that still has a devices sidebar, trash, and thumbnails, which is
 * exactly the set that depends on modules/gvfs.c + modules/thumbnails.c
 * being installed first (manifest order is the dependency graph, §4).
 *
 * Void capitalises the package (Thunar); xbps.map carries the row.
 * thunar-volman handles removable-media actions, the archive plugin adds
 * "Extract here" via xarchiver.
 *
 * "Open Terminal Here" needs exo and a role -> helper mapping, which is
 * modules/helpers.c - list it in the rice, not here: it is not
 * Thunar-specific, every exo-using app resolves the same roles through it.
 *
 * Thunar reads GTK settings, so its theming comes from modules/theming.c.
 * It does need a running daemon for the file picker to be fast - the i3
 * config execs `thunar --daemon`.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

int osrm_thunar(void) {
    static const char *const pkgs[] = { "thunar",
                                        "thunar-volman",
                                        "thunar-archive-plugin",
                                        "thunar-media-tags-plugin",
                                        "tumbler",
                                        NULL };
    return osr_pkg_install_step("Installing Thunar", pkgs);
}
