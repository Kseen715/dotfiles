/* modules/clang-format-23.c -- clang-format OSR_LLVM_MAJOR, the major
 * test/lint.sh formats this repo with, put on PATH ahead of an older distro
 * one. Nothing is added when the clang-format on PATH already meets it.
 * Otherwise apt.llvm.org where it carries this release (one package); else
 * LLVM's own release in /opt/llvm-<N>, shared with modules/clang-23.c and
 * upgraded within the major on every run.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("clang-format-23", clang_format_23, OSR_POSIX, NOT_THEMABLE)

/* build_clang_format_23 -- osr_step's thunk for the builder. */
static int build_clang_format_23(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_clang_format_23");
}

int osrm_clang_format_23(void) {
    if (osr_theme_only()) return 1;
    if (osr_clang_format_ok() && !osr_llvm_release_installed()) {
        osr_info("clang-format " OSR_LLVM_MAJOR " is already on PATH");
        return 1;
    }
    return osr_step("Installing clang-format " OSR_LLVM_MAJOR,
                    build_clang_format_23, NULL);
}
