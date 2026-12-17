/* modules/helvum.c -- Helvum PipeWire patchbay (GTK). Native, no config. An
 * available module: qpwgraph is the default patchbay in this rice.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_helvum(void) {
    static const char *const pkgs[] = { "helvum", NULL };
    return osr_pkg_install_step("Installing Helvum", pkgs);
}
