/* lib/rar_shim.h -- reading a RAR archive with libarchive's readers alone.
 *
 * thirdparty/rar.h carries libarchive 3.8.1's two RAR readers and nothing
 * else of libarchive. lib/rar_shim.c supplies the read stack they call: a
 * buffered reader over a FILE *, an error stash, an entry struct and a few
 * string helpers. Nothing of libarchive's API leaks through this header, so
 * nothing outside rar_shim.c includes thirdparty/rar.h.
 *
 * Not supported: multi-volume sets (only the named file is read) and
 * encrypted archives, which are refused with an error: osr never has a
 * passphrase to give.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_RAR_SHIM_H
#define OSR_RAR_SHIM_H

#include <stddef.h>
/* Sizes and offsets in an archive do not fit a 32-bit long, which is what
 * `long` is on the Windows tier this exists for. <stdint.h> is not C89, but
 * every compiler nob.c drives provides it in C89 mode, and thirdparty/rar.h
 * already depends on that. */
#include <stdint.h>

typedef struct OsrRar OsrRar;

/* One member, as much of it as lib/archive.c acts on. `name` and `symlink`
 * point into the reader and are valid until the next osr_rar_next(). */
typedef struct {
    const char *name;
    const char *symlink; /* NULL unless the member is a symlink */
    long mode;           /* permission bits; the type bits are in `kind` */
    int kind;            /* OSR_RAR_FILE / _DIR / _SYMLINK / _OTHER */
    int encrypted;
    int64_t size; /* -1 when the reader does not know it yet */
} OsrRarEntry;

enum { OSR_RAR_FILE = 0, OSR_RAR_DIR, OSR_RAR_SYMLINK, OSR_RAR_OTHER };

/* osr_rar_open -- open path as a RAR archive. NULL when it is not one or
 * cannot be opened; otherwise free it with osr_rar_close. */
OsrRar *osr_rar_open(const char *path);

/* osr_rar_next -- the next member's header into e: 1 filled, 0 at the end of
 * the archive, -1 on error (see osr_rar_error). Skips the unread rest of the
 * previous member. */
int osr_rar_next(OsrRar *r, OsrRarEntry *e);

/* osr_rar_read -- one block of the current member's contents. 1: *buf, *len
 * filled, valid until the next call, and *offset is where the block belongs
 * in the member (RAR stores sparse files, so blocks can skip). 0: member
 * finished. -1: error. */
int osr_rar_read(OsrRar *r, const void **buf, size_t *len, int64_t *offset);

/* osr_rar_error -- the last error's text, owned by r; "out of memory" for a
 * NULL r. */
const char *osr_rar_error(OsrRar *r);

/* osr_rar_close -- close the file and free r; NULL is a no-op. */
void osr_rar_close(OsrRar *r);

#endif /* OSR_RAR_SHIM_H */
