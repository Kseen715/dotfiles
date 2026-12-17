/* modules/celluloid.c -- Celluloid (mpv GTK frontend). Native, no config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_celluloid(void) {
    static const char *const pkgs[] = { "celluloid", NULL };
    return osr_pkg_install_step("Installing Celluloid", pkgs);
}
