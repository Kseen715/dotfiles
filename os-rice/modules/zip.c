/* modules/zip.c -- zip + unzip archivers. POSIX, C89. */
#include "../lib/module.h"

#include <stddef.h>

int osrm_zip(void) {
    static const char *const pkgs[] = { "zip", "unzip", NULL };
    return osr_pkg_install_step("Installing zip and unzip", pkgs);
}
