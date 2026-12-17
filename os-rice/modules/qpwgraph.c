/* modules/qpwgraph.c -- qpwgraph PipeWire patchbay. Native, no config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_qpwgraph(void) {
    static const char *const pkgs[] = { "qpwgraph", NULL };
    return osr_pkg_install_step("Installing qpwgraph", pkgs);
}
