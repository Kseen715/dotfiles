/* modules/printer.c -- CUPS, the Samba/SMB client, scanning and the Canon
 * captdriver (AUR). A real-hardware concern (§9); services go through
 * osr_service_enable (§8).
 *
 * The half people forget: cups alone prints to a queue you have no GUI to
 * create. system-config-printer is that GUI; gutenprint/hplip are the driver
 * sets for everything that is not driverless; cups-pdf gives a "Print to file"
 * queue. Driverless network printers additionally need mDNS (modules/avahi.c).
 *
 * Scanning: sane is the backend, sane-airscan adds driverless (eSCL/WSD)
 * network scanners, simple-scan is the GUI.
 *
 * captdriver is the Canon CAPT vendor driver and is packaged almost nowhere
 * (AUR on Arch, absent on Void/Debian/Alpine). Everything except a CAPT-only
 * Canon prints fine without it, so a missing package degrades to a warning
 * instead of aborting the whole rice (§9).
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

int osrm_printer(void) {
    static const char *const smb[] = { "smbclient", "cups", "samba", NULL };
    static const char *const drivers[] = { "cups-pdf", "system-config-printer",
                                           "gutenprint", "hplip", NULL };
    static const char *const scan[] = { "sane", "sane-airscan", "simple-scan",
                                        NULL };
    static const char *const canon[] = { "captdriver", NULL };
    char *argv[3];
    int ok;

    ok = osr_pkg_install_step("Installing printing + SMB", smb);
    ok =
        osr_pkg_install_step("Installing printer drivers + GUI", drivers) && ok;
    ok = osr_pkg_install_step("Installing scanner support", scan) && ok;
    /* Optional: only Canon CAPT printers need it, and most distros do not carry
     * it at all - so its absence must not take the rest of printing down. */
    if (!osr_pkg_install_step_try("Installing Canon captdriver", canon))
        osr_warn("captdriver is not available on this distro - skipping "
                 "(only Canon CAPT printers need it)");

    /* samba refuses to start without one, and ships none on some distros. */
    if (!file_exists("/etc/samba/smb.conf")) {
        (void)osr_mkdir_p_root("/etc/samba");
        argv[0] = (char *)"touch";
        argv[1] = (char *)"/etc/samba/smb.conf";
        argv[2] = NULL;
        (void)osr_run_root(argv);
    }
    ok = osr_service_enable("smb") && ok;
    return osr_service_enable("cups") && ok;
}
