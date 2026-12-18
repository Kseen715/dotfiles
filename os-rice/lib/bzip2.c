/* lib/bzip2.c -- the one translation unit that defines the vendored bzip2
 * (thirdparty/bzip2.h, a single-header library). lib/archive.c includes the
 * header for its declarations only.
 */
/* BZ_STRICT_ANSI drops upstream's one fdopen() call, for BZ2_bzdopen, which
 * nothing here uses: fdopen is not C89, and clang makes the undeclared call
 * an error under -std=c89. */
#define BZ_STRICT_ANSI
#define BZIP2_IMPLEMENTATION
#include "../thirdparty/bzip2.h"
