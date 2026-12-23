/* modules/dbdelve.c -- DBDelve, a database client: the AUR package on Arch, the
 * upstream release elsewhere (provide_dbdelve in lib/build_apps.c), which also
 * updates itself. Its connections and settings are user data, left alone (§5).
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_dbdelve(void) {
    static const char *const pkgs[] = { "dbdelve", NULL };
    return osr_pkg_install_step("Installing DBDelve", pkgs);
}
