/* modules/openssh.c -- OpenSSH client and server, with sshd enabled. The
 * service goes through osr_service_enable so it works on any init (§8), not
 * just systemd's systemctl.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("openssh", openssh, OSR_POSIX, NOT_THEMABLE)

int osrm_openssh(void) {
    static const char *const pkgs[] = { "openssh", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing OpenSSH", pkgs);
    return osr_service_enable("sshd") && ok;
}
