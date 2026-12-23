/* modules/pdfcraft.c -- PdfCraft, PDF editing.
 * The vendor's native package (provide_pdfcraft, lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_pdfcraft(void) {
    static const char *const pkgs[] = { "pdfcraft", NULL };
    return osr_pkg_install_step("Installing PdfCraft", pkgs);
}
