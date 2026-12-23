/* modules/vmware-init.c -- VMware guest tools + driver, only under a VMware
 * hypervisor, keyed on OSR_VIRT. Hardware/VM-dependent (§9).
 * POSIX, C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("vmware-init", vmware_init, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_SKIP)
OSR_NEED("virt", "==", "vmware", NEED_SKIP)
OSR_NEED("session", "==", "x11", NEED_HINT)

int osrm_vmware_init(void) {
    static const char *const tools[] = { "open-vm-tools",
                                         "open-vm-tools-desktop", "mesa",
                                         NULL };
    static const char *const xorg[] = { "xf86-video-vmware", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing VMware guest tools", tools);
    ok = osr_pkg_install_step("Installing VMware Xorg driver", xorg) && ok;
    ok = osr_service_enable("vmtoolsd") && ok;
    return osr_service_enable("vmware-vmblock-fuse") && ok;
}
