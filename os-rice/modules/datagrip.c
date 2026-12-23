/* modules/datagrip.c -- DataGrip, JetBrains' database IDE, from the vendor
 * tarball: JetBrains publishes no repo and no deb/rpm for Linux, so every
 * target takes the same route (any.map -> source:provide_datagrip). The tree
 * carries its own JBR and lands in /opt/datagrip, with a
 * /usr/local/bin/datagrip launcher and a menu entry.
 *
 * The builder is called directly rather than through `osr_pkg_install`: the
 * source: provider's probe is `command -v datagrip` (§4), which any installed
 * version satisfies, so the IDE would never update. The builder compares
 * /opt/datagrip's product-info.json against JetBrains' release feed instead,
 * which makes `osr module datagrip` the upgrade path.
 *
 * Copies this module does not own (Toolbox, snap, flatpak, a distro or AUR
 * package, a hand-unpacked /opt/DataGrip-*) are reported by the builder and
 * left alone (§5). One earlier on PATH is the one `datagrip` opens.
 *
 * Settings are not layered (§5): ~/.config/JetBrains/DataGrip<version>/ is XML
 * the IDE rewrites on exit, and it holds data source definitions, user data.
 * The license is per-user and interactive, so the first launch asks for it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("datagrip", datagrip, OSR_POSIX, NOT_THEMABLE)
/* glibc: the newest symbol version it asks for (objdump -T). disk: 3.3 GiB
 * installed, unpacked beside its 1 GiB archive. */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.28", NEED_FAIL)
OSR_NEED("disk", ">=", "5GiB", NEED_WARN)

/* build_datagrip -- osr_step's thunk for the provide_datagrip builder. */
static int build_datagrip(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_datagrip");
}

int osrm_datagrip(void) {
    int ok = osr_step("Installing DataGrip", build_datagrip, NULL);
    osr_info(
        "DataGrip installed to /opt/datagrip - run 'datagrip' or use the menu "
        "entry; the first launch asks for a license");
    return ok;
}
