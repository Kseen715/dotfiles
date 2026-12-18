/* lib/bearssl.c -- the one translation unit that defines the vendored TLS
 * stack (thirdparty/bearssl.h, a single-header library). lib/tls.c includes
 * the header for its declarations only, so the 63k lines of upstream are
 * compiled once here and cached, not with each rebuild of tls.c.
 *
 * Built only where the target needs its own TLS (nob.c's tls_srcs: legacy
 * Windows, or NOB_TLS=1); elsewhere curl, wget or WinINet bring theirs.
 */
#define BEARSSL_IMPLEMENTATION
#include "../thirdparty/bearssl.h"
