/* modules/clang-format.c -- clang-format, at the major test/lint.sh formats
 * this repo with (OSR_LLVM_MAJOR): other majors lay out some constructs
 * differently. The distro package first; on an apt release whose package is
 * older, clang-format-<N> from apt.llvm.org, LLVM's own repository, so apt
 * keeps it current, when it carries this release. Otherwise the older
 * clang-format stays, with a warning: it still works.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("clang-format", clang_format, OSR_POSIX, NOT_THEMABLE)

/* build_clang_format -- osr_step's thunk for the apt.llvm.org builder. */
static int build_clang_format(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_clang_format");
}

int osrm_clang_format(void) {
    static const char *const pkgs[] = { "clang-format", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing clang-format", pkgs);
    if (!ok || osr_theme_only() || osr_clang_format_ok()) return ok;

    if (strcmp(osr_mod_pkg(), "apt") == 0)
        return osr_step(
            "Checking apt.llvm.org for clang-format " OSR_LLVM_MAJOR,
            build_clang_format, NULL);
    osr_warn("clang-format is older than " OSR_LLVM_MAJOR
             " here, and this distro has no newer one");
    return 1;
}
