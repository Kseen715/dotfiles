/* modules/amnezia-vpn.c -- AmneziaVPN client: aur:amneziavpn-bin on Arch,
 * elsewhere source:provide_amneziavpn (the upstream QtIFW installer on
 * x86_64, a source build on other arches).
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("amnezia-vpn", amnezia_vpn, OSR_POSIX, NOT_THEMABLE)
/* glibc: what the service in the upstream installer asks for (objdump -T). A
 * warning, since the AUR package and the source build are other routes. */
OSR_NEED("glibc", ">=", "2.38", NEED_WARN)
OSR_PACKAGES(amnezia_vpn, "Installing AmneziaVPN", "amneziavpn")
