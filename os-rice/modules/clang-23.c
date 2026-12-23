/* modules/clang-23.c -- LLVM OSR_LLVM_MAJOR: clang, clang++, clang-format,
 * clang-tidy, clangd and ld.lld, put on PATH ahead of an older distro clang,
 * for the releases whose own LLVM is older. Nothing is added when the clang
 * and clang-format on PATH already meet the major. Otherwise apt.llvm.org
 * where it carries this release, so apt keeps it current; else LLVM's own
 * release in /opt/llvm-<N>, upgraded within the major on every run.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("clang-23", clang_23, OSR_POSIX, NOT_THEMABLE)

/* build_llvm -- osr_step's thunk for the LLVM builder. */
static int build_llvm(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_llvm");
}

int osrm_clang_23(void) {
    if (osr_theme_only()) return 1;
    if (osr_llvm_ok() && !osr_llvm_release_installed()) {
        osr_info("clang and clang-format " OSR_LLVM_MAJOR
                 " are already on PATH");
        return 1;
    }
    return osr_step("Installing LLVM " OSR_LLVM_MAJOR, build_llvm, NULL);
}
