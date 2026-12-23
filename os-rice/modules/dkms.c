/* modules/dkms.c -- DKMS + kernel headers for every installed kernel flavor.
 * Headers must match the *running* kernel, so this is validated on hardware,
 * not in CI (§9). Fedora's dkms brings the matching headers itself.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("dkms", dkms, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_SKIP)

/* Kernel -- a package that keeps one kernel flavor current, and the one that
 * keeps its headers so. */
typedef struct {
    const char *image;
    const char *headers;
} Kernel;

static const Kernel kernels[] = {
    /* Arch */
    { "linux", "linux-headers" },
    { "linux-lts", "linux-lts-headers" },
    { "linux-zen", "linux-zen-headers" },
    /* Debian */
    { "linux-image-amd64", "linux-headers-amd64" },
    { "linux-image-arm64", "linux-headers-arm64" },
    { "linux-image-cloud-amd64", "linux-headers-cloud-amd64" },
    { "linux-image-rt-amd64", "linux-headers-rt-amd64" },
    /* Ubuntu */
    { "linux-image-generic", "linux-headers-generic" },
    { "linux-image-generic-hwe-22.04", "linux-headers-generic-hwe-22.04" },
    { "linux-image-generic-hwe-24.04", "linux-headers-generic-hwe-24.04" },
    { "linux-image-generic-hwe-26.04", "linux-headers-generic-hwe-26.04" },
    { "linux-image-lowlatency", "linux-headers-lowlatency" },
    { "linux-image-virtual", "linux-headers-virtual" },
    { NULL, NULL }
};

int osrm_dkms(void) {
    static const char *const dkms[] = { "dkms", NULL };
    const Kernel *k;
    int ok;

    ok = osr_pkg_install_step("Installing DKMS", dkms);
    /* Headers for the kernels this box actually has, not for all of them: a
     * headers package for a kernel that is not installed is a pointless
     * download and, on a rerun, a pointless upgrade. */
    for (k = kernels; k->image != NULL; k++) {
        const char *one[2];
        Str desc;

        if (!osr_pkg_native_installed(k->image)) continue;
        str_init(&desc);
        str_addzz(&desc, "Installing ", k->headers, (const char *)NULL);
        one[0] = k->headers;
        one[1] = NULL;
        ok = osr_pkg_install_step(str_text(&desc), one) && ok;
        str_free(&desc);
    }
    return ok;
}
