/* lib/zstd.c -- the one translation unit that defines the vendored zstd
 * decoder (thirdparty/zstd.h, a single-header library). Every other unit
 * includes the header for its declarations only, so the 25k lines of upstream
 * are compiled once here and cached, not with each of their rebuilds.
 */
/* musl's <limits.h> keeps PATH_MAX behind the POSIX feature test, and
 * Alpine's fortify-headers <stdlib.h>, which upstream includes, refuses to
 * fortify realpath() without it. lib/archive.c opts in for the same reason.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

/* Upstream's prefetch hint breaks two compilers: tcc defines no __GNUC__ and
 * falls through to aarch64 `prfm` asm it cannot compile, and pcc defines
 * __GNUC__ but has a one-argument __builtin_prefetch ("wrong argument count
 * to __builtin_prefetch"). Dropping the hint only costs speed. */
#if defined(__TINYC__) || defined(__PCC__)
#define NO_PREFETCH 1
#endif

#include <limits.h> /* PATH_MAX, before upstream reaches <stdlib.h> */

#define ZSTD_IMPLEMENTATION
#include "../thirdparty/zstd.h"
