/* modules/amnezia-vpn.c -- AmneziaVPN client: aur:amneziavpn-bin on Arch,
 * elsewhere source:provide_amneziavpn (the upstream QtIFW installer on
 * x86_64, a source build on other arches).
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_amnezia_vpn(void) {
    static const char *const pkgs[] = { "amneziavpn", NULL };
    return osr_pkg_install_step("Installing AmneziaVPN", pkgs);
}
