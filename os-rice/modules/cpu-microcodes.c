/* modules/cpu-microcodes.c -- CPU microcode package for the detected vendor
 * (OSR_CPU_VENDOR, from lib/detect.c). Hardware-dependent: correct only on
 * the machine it runs on (§9).
 *
 * Two things the package alone does not do:
 *
 *   - On Void the blob is nonfree and the repo is opt-in, so installing the
 *     name only produces "package not found". osr_pkg_nonfree() enables the
 *     repo, announced and declinable with OSR_NONFREE=0: Void keeps more
 *     than microcode behind it, so the package layer owns that decision.
 *   - Early microcode is read from the initramfs, before the root filesystem
 *     exists. The package only writes /usr/lib/firmware, so without a rebuild
 *     the update reaches no boot. Late loading through /sys is no fallback:
 *     current kernels ship it off, and it cannot fix errata latched at boot.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("cpu-microcodes", cpu_microcodes, OSR_POSIX, NOT_THEMABLE)

int osrm_cpu_microcodes(void) {
    static const char *const intel[] = { "intel-ucode", NULL };
    static const char *const amd[] = { "amd-ucode", NULL };
    const char *vendor = env_str("OSR_CPU_VENDOR", "");
    int ok;

    if (strcmp(vendor, "GenuineIntel") == 0) {
        if (!osr_pkg_nonfree("Intel microcode")) return 1;
        ok = osr_pkg_install_step("Installing Intel microcode", intel);
    } else if (strcmp(vendor, "AuthenticAMD") == 0) {
        ok = osr_pkg_install_step("Installing AMD microcode", amd);
    } else {
        osr_warnf("unknown CPU vendor '%s' - no microcode installed", vendor);
        return 1;
    }

    ok = osr_initramfs_regen() && ok;
    osr_info("microcode is loaded at boot - reboot for it to take effect");
    return ok;
}
