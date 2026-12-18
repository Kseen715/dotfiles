/* lib/archive.c -- see lib/archive.h.
 *
 * Two halves. The top one is the same on every tier: sniff the format from
 * magic bytes, walk the container, and write each member through one guarded
 * path. The bottom one is the ladder osr_extract runs, system tool first,
 * vendored decoder second.
 *
 * THE WRITE PATH IS A TRUST BOUNDARY. Member names come out of a downloaded
 * file, so `../../etc/cron.d/x` is a name an archive may contain and this
 * program must not honour. Every writer here goes through safe_dest (no
 * absolute path, no `..` component, no drive letter), open_member (no
 * symlink followed onto the member), make_symlink (no link pointing out) and
 * apply_mode (no setuid or setgid bit).
 *
 * C89 + POSIX, and C89 + Win32 where the systems differ (making a directory,
 * symlinks, permission bits).
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#define _DEFAULT_SOURCE  1
#define _BSD_SOURCE      1
#define _DARWIN_C_SOURCE 1
#endif

#include "archive.h"
#include "common.h"
#include "module.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utime.h>
#else
#include <direct.h>
#include <sys/stat.h>
#include <sys/utime.h>
#endif

#ifdef OSR_HAVE_ARCHIVE
#include "../thirdparty/bzip2.h"
#include "../thirdparty/lzmasdk.h"
#include "../thirdparty/miniz.h"
#include "../thirdparty/zstd.h"
#include "rar_shim.h"
#endif

enum {
    FMT_UNKNOWN = 0,
    FMT_TAR,
    FMT_GZIP,
    FMT_BZIP2,
    FMT_XZ,
    FMT_ZSTD,
    FMT_ZIP,
    FMT_7Z,
    FMT_RAR,
    FMT_AR
};

static const char *const fmt_names[] = { "",     "tar", "gzip", "bzip2", "xz",
                                         "zstd", "zip", "7z",   "rar",   "ar" };

/* MAX_DEPTH -- how many layers of "this decompresses to another archive" to
 * follow. A .tar.gz is two; a file that claims more than four is a bomb aimed
 * at the recursion, not an archive. */
#define MAX_DEPTH 4

/* ------------------------------------------------------------------
 * sniffing
 * --------------------------------------------------------------- */

/* sniff_bytes -- the FMT_* the first n bytes of a file announce, FMT_UNKNOWN
 * when none. */
static int sniff_bytes(const unsigned char *b, size_t n) {
    if (n >= 6
        && memcmp(b,
                  "\xfd"
                  "7zXZ\0",
                  6)
               == 0)
        return FMT_XZ;
    if (n >= 6 && memcmp(b, "7z\xbc\xaf\x27\x1c", 6) == 0) return FMT_7Z;
    if (n >= 8 && memcmp(b, "!<arch>\n", 8) == 0) return FMT_AR;
    if (n >= 7 && memcmp(b, "Rar!\x1a\x07", 6) == 0) return FMT_RAR;
    if (n >= 4 && memcmp(b, "\x28\xb5\x2f\xfd", 4) == 0) return FMT_ZSTD;
    if (n >= 4 && memcmp(b, "PK", 2) == 0
        && (b[2] == 3 || b[2] == 5 || b[2] == 7))
        return FMT_ZIP;
    if (n >= 4 && memcmp(b, "BZh", 3) == 0 && b[3] >= '1' && b[3] <= '9')
        return FMT_BZIP2;
    if (n >= 2 && b[0] == 0x1f && b[1] == 0x8b) return FMT_GZIP;
    /* tar has no magic at offset 0: "ustar" is 257 bytes in. A v7 tar, which
     * lacks even that, reads as unknown. */
    if (n >= 265
        && (memcmp(b + 257, "ustar\0", 6) == 0
            || memcmp(b + 257, "ustar  ", 7) == 0))
        return FMT_TAR;
    return FMT_UNKNOWN;
}

/* sniff_file -- sniff_bytes over the first 512 bytes of path, FMT_UNKNOWN
 * when it cannot be read. */
static int sniff_file(const char *path) {
    unsigned char b[512];
    size_t n;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return FMT_UNKNOWN;
    memset(b, 0, sizeof(b));
    n = fread(b, 1, sizeof(b), f);
    fclose(f);
    return sniff_bytes(b, n);
}

const char *osr_archive_format(const char *path) {
    if (path == NULL) return "";
    return fmt_names[sniff_file(path)];
}

void osr_extract_init(OsrExtract *o) {
    if (o == NULL) return;
    o->archive = NULL;
    o->dest_dir = NULL;
    o->strip_components = 0;
    o->as_root = 0;
    o->as_user = 0;
    o->quiet = 0;
    o->allow_system = 1;
}

/* ------------------------------------------------------------------
 * the write path -- the trust boundary
 * --------------------------------------------------------------- */

/* safe_dest -- where the member name may land: 1 with dest_dir/<name> in out,
 * leading components stripped and "." ones dropped, else 0 (warned unless
 * the name was merely stripped away or too long). Refused: a leading
 * separator, a drive letter or UNC prefix, a ".." component. Both separators
 * count on every system: a zip written on Windows carries backslashes. */
static int safe_dest(const OsrExtract *o, const char *name, char *out,
                     unsigned long out_sz) {
    /* Over 40 lines: each refusal is its own case. */
    char clean[OSR_PATH_MAX];
    const char *p = name;
    unsigned long w = 0;
    int strip = o->strip_components;

    if (name == NULL || name[0] == '\0') return 0;
    if (name[0] == '/' || name[0] == '\\') {
        osr_warnf("archive: refusing absolute member %s", name);
        return 0;
    }
    if (name[1] == ':') {
        osr_warnf("archive: refusing member with a drive letter %s", name);
        return 0;
    }

    while (*p != '\0') {
        const char *end = p;
        unsigned long len;
        while (*end != '\0' && *end != '/' && *end != '\\') end++;
        len = (unsigned long)(end - p);
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            osr_warnf("archive: refusing path traversal in %s", name);
            return 0;
        }
        if (len != 0 && !(len == 1 && p[0] == '.')) {
            if (strip > 0) {
                strip--;
            } else {
                if (w + len + 2 > sizeof(clean)) return 0;
                if (w > 0) clean[w++] = '/';
                memcpy(clean + w, p, len);
                w += len;
            }
        }
        p = (*end == '\0') ? end : end + 1;
    }
    clean[w] = '\0';
    if (w == 0) return 0; /* stripped away: a member this run does not want */
    return osr_path_join(out, out_sz, o->dest_dir, clean);
}

/* make_parents -- create the directory path lives in. Returns 1 on success.
 */
static int make_parents(const char *path) {
    char dir[OSR_PATH_MAX];
    osr_dirname(path, dir, sizeof(dir));
    if (dir[0] == '\0' || strcmp(dir, ".") == 0) return 1;
    return osr_mkdir_parents(dir);
}

/* open_member -- the member's file opened for writing, its directory created,
 * or NULL. Opened without following a symlink already sitting there: an
 * archive that ships `a` as a link to /etc/passwd and then `a` as a file is
 * refused by O_NOFOLLOW. Without O_NOFOLLOW (Windows, pre-2008 POSIX) the
 * remove() first gets most of the way. */
static FILE *open_member(const char *path) {
#ifndef _WIN32
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
    int fd;
    FILE *f;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    if (!make_parents(path)) return NULL;
    remove(path);
    fd = open(path, flags, 0600);
    if (fd < 0) {
        osr_warnf("archive: cannot write %s: %s", path, strerror(errno));
        return NULL;
    }
    f = fdopen(fd, "wb");
    if (f == NULL) close(fd);
    return f;
#else
    FILE *f;
    if (!make_parents(path)) return NULL;
    remove(path);
    f = fopen(path, "wb");
    if (f == NULL) osr_warnf("archive: cannot write %s", path);
    return f;
#endif
}

/* apply_mode -- chmod path to mode's permission bits (none when mode <= 0),
 * setuid and setgid dropped: a 04755 member written as root is a root shell,
 * and nothing os-rice unpacks needs one. A no-op on Windows. */
static void apply_mode(const char *path, long mode) {
#ifndef _WIN32
    if (mode <= 0) return;
    chmod(path, (mode_t)(mode & 0777));
#else
    (void)path;
    (void)mode;
#endif
}

/* apply_mtime -- set path's access and modification times to mtime, unless
 * it is not positive. */
static void apply_mtime(const char *path, long mtime) {
    struct utimbuf t;
    if (mtime <= 0) return;
    t.actime = (time_t)mtime;
    t.modtime = (time_t)mtime;
    utime(path, &t);
}

/* make_dir_member -- a directory member: path created with its parents and
 * given mode. Returns 0 when it cannot be created. */
static int make_dir_member(const char *path, long mode) {
    if (!osr_mkdir_parents(path)) return 0;
    apply_mode(path, mode);
    return 1;
}

/* make_symlink -- a symlink member at path pointing to target. A target that
 * is absolute or has a `..` component is refused (0, warned): a later member
 * could be written through it. Windows has no symlink an unprivileged process
 * may create, so there it is skipped with a warning and returns 1. */
static int make_symlink(const char *target, const char *path) {
#ifndef _WIN32
    const char *p;
    if (target == NULL || target[0] == '\0') return 0;
    if (target[0] == '/') {
        osr_warnf("archive: refusing absolute symlink %s -> %s", path, target);
        return 0;
    }
    for (p = target; *p != '\0'; p++) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')
            && (p == target || p[-1] == '/')) {
            osr_warnf("archive: refusing escaping symlink %s -> %s", path,
                      target);
            return 0;
        }
    }
    if (!make_parents(path)) return 0;
    remove(path);
    if (symlink(target, path) != 0) {
        osr_warnf("archive: cannot link %s: %s", path, strerror(errno));
        return 0;
    }
    return 1;
#else
    (void)target;
    osr_warnf("archive: skipping symlink %s (not supported here)", path);
    return 1;
#endif
}

/* copy_stream -- copy exactly bytes from in to out. Returns 0 on a short read
 * or a failed write. */
static int copy_stream(FILE *in, FILE *out, int64_t bytes) {
    char buf[16384];
    while (bytes > 0) {
        size_t want = sizeof(buf);
        size_t got;
        if ((int64_t)want > bytes) want = (size_t)bytes;
        got = fread(buf, 1, want, in);
        if (got == 0) return 0;
        if (fwrite(buf, 1, got, out) != got) return 0;
        bytes -= (int64_t)got;
    }
    return 1;
}

/* ------------------------------------------------------------------
 * tar
 * --------------------------------------------------------------- */

/* tar is 512-byte blocks, a header being one. Three dialects are in the wild
 * among the downloads: plain ustar, GNU 'L'/'K' long-name members (whose
 * contents are the next member's name or link), and pax 'x' headers ("len
 * key=value\n" records, of which only `path` and `linkpath` matter here:
 * ownership, ACLs and fine-grained times are not restored). */

#define TAR_BLK 512

typedef struct {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char pad[12];
} TarHdr;

/* tar_octal -- the number in a header field of n bytes: octal digits
 * (spaces and NULs skipped), or GNU's base-256 when the high bit is set. */
static int64_t tar_octal(const char *p, size_t n) {
    int64_t v = 0;
    size_t i;
    if ((unsigned char)p[0] & 0x80) {
        v = (int64_t)((unsigned char)p[0] & 0x7f);
        for (i = 1; i < n; i++) v = (v << 8) | (unsigned char)p[i];
        return v;
    }
    for (i = 0; i < n; i++) {
        if (p[i] == ' ' || p[i] == '\0') continue;
        if (p[i] < '0' || p[i] > '7') break;
        v = v * 8 + (p[i] - '0');
    }
    return v;
}

/* tar_checksum_ok -- does the header's checksum field match its bytes, the
 * field itself counted as spaces. */
static int tar_checksum_ok(const TarHdr *h) {
    const unsigned char *b = (const unsigned char *)h;
    long sum = 0;
    int i;
    for (i = 0; i < TAR_BLK; i++) sum += (i >= 148 && i < 156) ? ' ' : b[i];
    return sum == (long)tar_octal(h->chksum, sizeof(h->chksum));
}

/* tar_skip -- read past exactly bytes of f. Returns 0 on a short read. */
static int tar_skip(FILE *f, int64_t bytes) {
    char buf[TAR_BLK];
    while (bytes > 0) {
        size_t want = (size_t)(bytes < TAR_BLK ? bytes : TAR_BLK);
        if (fread(buf, 1, want, f) != want) return 0;
        bytes -= (int64_t)want;
    }
    return 1;
}

/* tar_padded -- size rounded up to whole blocks, what a body occupies. */
static int64_t tar_padded(int64_t size) {
    return (size + TAR_BLK - 1) / TAR_BLK * TAR_BLK;
}

/* tar_body_str -- out set to a member body of size bytes (at most 1 MiB),
 * its padding consumed: the payload of a long-name or pax member. Returns 0
 * on a short read or an oversized body. */
static int tar_body_str(FILE *f, int64_t size, Str *out) {
    int64_t left = size;
    char buf[TAR_BLK];
    str_reset(out);
    if (size < 0 || size > 1024L * 1024L) return 0;
    while (left > 0) {
        size_t take = (size_t)(left > TAR_BLK ? TAR_BLK : left);
        if (fread(buf, 1, TAR_BLK, f) != TAR_BLK) return 0;
        str_add(out, buf, take);
        left -= (int64_t)take;
    }
    return 1;
}

/* pax_lookup -- out set to key's value in the n bytes of pax records
 * ("<len> <key>=<value>\n", len counting itself); out is left alone when
 * key is absent, the records are malformed, or the value does not fit. */
static void pax_lookup(const char *rec, size_t n, const char *key, char *out,
                       unsigned long out_sz) {
    size_t i = 0;
    size_t klen = strlen(key);
    while (i < n) {
        size_t len = 0, j = i;
        while (j < n && rec[j] >= '0' && rec[j] <= '9')
            len = len * 10 + (size_t)(rec[j++] - '0');
        if (len == 0 || i + len > n || j >= n || rec[j] != ' ') return;
        j++;
        if (j + klen + 1 <= i + len && strncmp(rec + j, key, klen) == 0
            && rec[j + klen] == '=') {
            size_t vlen = (i + len) - (j + klen + 1);
            if (vlen > 0 && rec[i + len - 1] == '\n') vlen--;
            if (vlen + 1 <= out_sz) {
                memcpy(out, rec + j + klen + 1, vlen);
                out[vlen] = '\0';
            }
            return;
        }
        i += len;
    }
}

/* tar_meta -- a GNU long-name/long-link member or a pax header, read into
 * the name and link the next ordinary member takes. 1 when h was one of
 * those, 0 for an ordinary member, -1 on a short read. */
static int tar_meta(const TarHdr *h, FILE *f, int64_t size, Str *next_name,
                    Str *next_link, Str *pax) {
    char v[OSR_PATH_MAX];

    if (h->typeflag == 'L' || h->typeflag == 'K') {
        Str *dst = (h->typeflag == 'L') ? next_name : next_link;
        return tar_body_str(f, size, dst) ? 1 : -1;
    }
    if (h->typeflag != 'x' && h->typeflag != 'X' && h->typeflag != 'g')
        return 0;
    if (!tar_body_str(f, size, pax)) return -1;
    if (h->typeflag == 'g') return 1;

    v[0] = '\0';
    pax_lookup(str_text(pax), pax->len, "path", v, sizeof(v));
    if (v[0] != '\0') {
        str_reset(next_name);
        str_addz(next_name, v);
    }
    v[0] = '\0';
    pax_lookup(str_text(pax), pax->len, "linkpath", v, sizeof(v));
    if (v[0] != '\0') {
        str_reset(next_link);
        str_addz(next_link, v);
    }
    return 1;
}

/* tar_names -- the member's name and link target into OSR_PATH_MAX buffers,
 * then the pending long names cleared. A long-name member's payload wins;
 * else ustar splits a name over 100 bytes into prefix + name. A name that
 * does not fit comes back empty. */
static void tar_names(const TarHdr *h, Str *next_name, Str *next_link,
                      char *name, char *link) {
    if (next_name->len > 0) {
        if (!osr_copy_bounded(name, OSR_PATH_MAX, str_text(next_name)))
            name[0] = '\0';
    } else {
        char base[101];
        memcpy(base, h->name, 100);
        base[100] = '\0';
        if (h->prefix[0] != '\0' && memcmp(h->magic, "ustar", 5) == 0) {
            char pre[156];
            memcpy(pre, h->prefix, 155);
            pre[155] = '\0';
            if (!osr_path_join(name, OSR_PATH_MAX, pre, base)) name[0] = '\0';
        } else if (!osr_copy_bounded(name, OSR_PATH_MAX, base)) {
            name[0] = '\0';
        }
    }
    if (next_link->len > 0) {
        if (!osr_copy_bounded(link, OSR_PATH_MAX, str_text(next_link)))
            link[0] = '\0';
    } else {
        memcpy(link, h->linkname, 100);
        link[100] = '\0';
    }
    str_reset(next_name);
    str_reset(next_link);
}

/* tar_file -- a regular member's body into dest with its mode and mtime,
 * then the block padding after it skipped. 0 ends the walk. */
static int tar_file(FILE *f, const TarHdr *h, int64_t size, const char *name,
                    const char *dest) {
    FILE *out;

    out = open_member(dest);
    if (out == NULL) return 0;
    if (!copy_stream(f, out, size)) {
        fclose(out);
        osr_warnf("archive: truncated tar member %s", name);
        return 0;
    }
    fclose(out);
    apply_mode(dest, (long)tar_octal(h->mode, sizeof(h->mode)));
    apply_mtime(dest, (long)tar_octal(h->mtime, sizeof(h->mtime)));
    if (size % TAR_BLK != 0 && !tar_skip(f, TAR_BLK - (size % TAR_BLK)))
        return 0;
    return 1;
}

/* tar_member -- one ordinary member written out at dest. 0 ends the walk. */
static int tar_member(FILE *f, const TarHdr *h, int64_t size, const char *name,
                      const char *link, const char *dest) {
    switch (h->typeflag) {
    case '5':
        make_dir_member(dest, (long)tar_octal(h->mode, sizeof(h->mode)));
        break;
    case '1': /* a hard link is made as a symlink */
    case '2': make_symlink(link, dest); break;
    case '3':
    case '4':
    case '6':
        /* Device and FIFO members. A dotfiles install has no business
         * creating either, and creating one needs privilege anyway. */
        osr_warnf("archive: skipping special file %s", name);
        break;
    default: return tar_file(f, h, size, name, dest);
    }
    return tar_skip(f, tar_padded(size));
}

/* extract_tar -- every member of the tar stream f into o->dest_dir. Returns 0
 * on a bad header or a failed write. */
static int extract_tar(const OsrExtract *o, FILE *f) {
    TarHdr h;
    Str next_name, next_link, pax;
    char name[OSR_PATH_MAX], link[OSR_PATH_MAX], dest[OSR_PATH_MAX];
    int empty = 0, ok = 1;

    str_initv(&next_name, &next_link, &pax, (Str *)NULL);

    while (ok && fread(&h, 1, TAR_BLK, f) == TAR_BLK) {
        int64_t size;
        int meta;

        if (h.name[0] == '\0' && h.chksum[0] == '\0') {
            /* Two zero blocks end the archive; one alone is padding. */
            if (++empty >= 2) break;
            continue;
        }
        empty = 0;
        if (!tar_checksum_ok(&h)) {
            osr_warnf("archive: bad tar header checksum");
            ok = 0;
            break;
        }

        size = tar_octal(h.size, sizeof(h.size));
        meta = tar_meta(&h, f, size, &next_name, &next_link, &pax);
        if (meta != 0) {
            ok = meta > 0;
            continue;
        }
        tar_names(&h, &next_name, &next_link, name, link);
        if (name[0] == '\0' || !safe_dest(o, name, dest, sizeof(dest)))
            ok = tar_skip(f, tar_padded(size));
        else
            ok = tar_member(f, &h, size, name, link, dest);
    }

    str_freev(&next_name, &next_link, &pax, (Str *)NULL);
    return ok;
}

/* ------------------------------------------------------------------
 * ar -- the container a .deb is
 * --------------------------------------------------------------- */

/* extract_ar -- every member of the ar archive f into o->dest_dir. Each
 * member is a 60-byte header (name 16, mtime 12, uid 6, gid 6, mode 8, size
 * 10 in decimal, then "`\n") and its bytes, padded to an even offset.
 *
 * shortcut: only the short-name form, which every .deb member
 * (debian-binary, control.tar.*, data.tar.*) fits; add GNU's "//" table and
 * BSD's "#1/<len>" the day a toolchain .a has to be unpacked. */
static int extract_ar(const OsrExtract *o, FILE *f) {
    char hdr[60];
    char name[17];
    char dest[OSR_PATH_MAX];

    if (fseek(f, 8, SEEK_SET) != 0) return 0;
    while (fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr)) {
        int64_t size;
        int i;
        FILE *out;

        if (hdr[58] != '`' || hdr[59] != '\n') {
            osr_warnf("archive: bad ar member header");
            return 0;
        }
        memcpy(name, hdr, 16);
        name[16] = '\0';
        for (i = 15; i >= 0 && (name[i] == ' ' || name[i] == '/'); i--)
            name[i] = '\0';
        size = 0;
        for (i = 48; i < 58 && hdr[i] >= '0' && hdr[i] <= '9'; i++)
            size = size * 10 + (hdr[i] - '0');

        if (name[0] == '\0' || !safe_dest(o, name, dest, sizeof(dest))) {
            if (fseek(f, (long)(size + (size & 1)), SEEK_CUR) != 0) return 0;
            continue;
        }
        out = open_member(dest);
        if (out == NULL) return 0;
        if (!copy_stream(f, out, size)) {
            fclose(out);
            osr_warnf("archive: truncated ar member %s", name);
            return 0;
        }
        fclose(out);
        if ((size & 1) != 0 && fseek(f, 1, SEEK_CUR) != 0) return 0;
    }
    return 1;
}

#ifdef OSR_HAVE_ARCHIVE

/* ------------------------------------------------------------------
 * the single-stream decompressors
 * --------------------------------------------------------------- */

/* Each decoder turns one compressed file into one plain file, which the tar
 * reader then walks: streaming the two together would need a coroutine or a
 * thread. Each returns 1 when the stream decoded to its end and every byte
 * was written. Buffers: 64 KiB in, 256 KiB out; the download that produced
 * the file took far longer than any buffer size saves. */
#define DEC_IN  65536
#define DEC_OUT 262144

/* gzip_skip_header -- read past a gzip member header (extra field, name,
 * comment and header CRC included). Returns 0 when it is not deflate gzip or
 * is cut short. */
static int gzip_skip_header(FILE *in) {
    int flg, c, i;
    unsigned xlen;
    if (fgetc(in) != 0x1f || fgetc(in) != 0x8b) return 0;
    if (fgetc(in) != 8) return 0; /* deflate is the only method defined */
    flg = fgetc(in);
    if (flg < 0) return 0;
    for (i = 0; i < 6; i++)
        if (fgetc(in) < 0) return 0; /* mtime, xfl, os */
    if (flg & 4) {
        int lo = fgetc(in), hi = fgetc(in);
        if (lo < 0 || hi < 0) return 0;
        xlen = (unsigned)lo | ((unsigned)hi << 8);
        while (xlen-- > 0)
            if (fgetc(in) < 0) return 0;
    }
    if (flg & 8)
        while ((c = fgetc(in)) != 0)
            if (c < 0) return 0;
    if (flg & 16)
        while ((c = fgetc(in)) != 0)
            if (c < 0) return 0;
    if (flg & 2) {
        if (fgetc(in) < 0 || fgetc(in) < 0) return 0;
    }
    return 1;
}

/* decode_gzip -- one gzip member from in to out, through tinfl: the vendored
 * miniz has no zlib API (MINIZ_NO_ZLIB_APIS). tinfl decodes into a 32 KiB
 * wrapping window, the deflate dictionary itself, flushed as it goes. */
static int decode_gzip(FILE *in, FILE *out) {
    /* Over 40 lines: decoder setup, the decode loop and teardown. */
    tinfl_decompressor *inf;
    unsigned char *ibuf, *dict;
    const unsigned char *next_in;
    size_t in_avail = 0, dict_ofs = 0;
    int ok = 1, done = 0;

    if (!gzip_skip_header(in)) return 0;
    inf = tinfl_decompressor_alloc();
    ibuf = (unsigned char *)malloc(DEC_IN);
    dict = (unsigned char *)malloc(TINFL_LZ_DICT_SIZE);
    if (inf == NULL || ibuf == NULL || dict == NULL) {
        if (inf != NULL) tinfl_decompressor_free(inf);
        free(ibuf);
        free(dict);
        return 0;
    }
    tinfl_init(inf);
    next_in = ibuf;

    while (ok && !done) {
        size_t in_bytes, out_bytes;
        tinfl_status st;
        mz_uint flags = 0;

        if (in_avail == 0) {
            in_avail = fread(ibuf, 1, DEC_IN, in);
            next_in = ibuf;
        }
        if (in_avail > 0) flags |= TINFL_FLAG_HAS_MORE_INPUT;
        in_bytes = in_avail;
        out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
        st = tinfl_decompress(inf, next_in, &in_bytes, dict, dict + dict_ofs,
                              &out_bytes, flags);
        in_avail -= in_bytes;
        next_in += in_bytes;
        if (out_bytes > 0
            && fwrite(dict + dict_ofs, 1, out_bytes, out) != out_bytes)
            ok = 0;
        dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
        if (st == TINFL_STATUS_DONE)
            done = 1;
        else if (st < TINFL_STATUS_DONE)
            ok = 0;
    }
    tinfl_decompressor_free(inf);
    free(ibuf);
    free(dict);
    return ok && done;
}

/* decode_bzip2 -- one bzip2 stream from in to out. */
static int decode_bzip2(FILE *in, FILE *out) {
    /* Over 40 lines: decoder setup, the decode loop and teardown. */
    bz_stream s;
    char *ibuf, *obuf;
    int ok = 1, done = 0;

    memset(&s, 0, sizeof(s));
    if (BZ2_bzDecompressInit(&s, 0, 0) != BZ_OK) return 0;
    ibuf = (char *)malloc(DEC_IN);
    obuf = (char *)malloc(DEC_OUT);
    if (ibuf == NULL || obuf == NULL) {
        free(ibuf);
        free(obuf);
        BZ2_bzDecompressEnd(&s);
        return 0;
    }

    while (ok && !done) {
        int r;
        if (s.avail_in == 0) {
            s.next_in = ibuf;
            s.avail_in = (unsigned int)fread(ibuf, 1, DEC_IN, in);
            if (s.avail_in == 0) {
                ok = 0;
                break;
            }
        }
        s.next_out = obuf;
        s.avail_out = DEC_OUT;
        r = BZ2_bzDecompress(&s);
        if (r != BZ_OK && r != BZ_STREAM_END) ok = 0;
        if (r == BZ_STREAM_END) done = 1;
        {
            size_t got = DEC_OUT - s.avail_out;
            if (got > 0 && fwrite(obuf, 1, got, out) != got) ok = 0;
        }
    }
    BZ2_bzDecompressEnd(&s);
    free(ibuf);
    free(obuf);
    return ok && done;
}

/* crc_tables_once -- build the LZMA SDK's CRC tables, once. Every xz and 7z
 * entry point assumes it was done; otherwise an xz header fails its own
 * check with SZ_ERROR_NO_ARCHIVE, which reads like a corrupt file. */
static void crc_tables_once(void) {
    static int done = 0;
    if (!done) {
        done = 1;
        CrcGenerateTable();
        Crc64GenerateTable();
    }
}

/* decode_xz -- one xz stream from in to out. */
static int decode_xz(FILE *in, FILE *out) {
    /* Over 40 lines: decoder setup, the decode loop and teardown. */
    CXzUnpacker u;
    Byte *ibuf, *obuf;
    size_t have = 0, used = 0;
    int ok = 1, done = 0;

    crc_tables_once();
    XzUnpacker_Construct(&u, &g_Alloc);
    XzUnpacker_Init(&u);
    ibuf = (Byte *)malloc(DEC_IN);
    obuf = (Byte *)malloc(DEC_OUT);
    if (ibuf == NULL || obuf == NULL) {
        free(ibuf);
        free(obuf);
        XzUnpacker_Free(&u);
        return 0;
    }

    while (ok && !done) {
        SizeT inlen, outlen;
        ECoderStatus status;
        int srcFinished = 0;
        SRes r;

        if (used == have) {
            have = fread(ibuf, 1, DEC_IN, in);
            used = 0;
            if (have == 0) srcFinished = 1;
        }
        inlen = have - used;
        outlen = DEC_OUT;
        r = XzUnpacker_Code(&u, obuf, &outlen, ibuf + used, &inlen, srcFinished,
                            CODER_FINISH_ANY, &status);
        if (r != SZ_OK) ok = 0;
        used += inlen;
        if (outlen > 0 && fwrite(obuf, 1, outlen, out) != outlen) ok = 0;
        if (status == CODER_STATUS_FINISHED_WITH_MARK
            || (srcFinished && inlen == 0 && outlen == 0))
            done = 1;
    }
    if (ok && !XzUnpacker_IsStreamWasFinished(&u)) ok = 0;
    XzUnpacker_Free(&u);
    free(ibuf);
    free(obuf);
    return ok;
}

/* decode_zstd -- one zstd frame from in to out. */
static int decode_zstd(FILE *in, FILE *out) {
    /* Over 40 lines: decoder setup, the decode loop and teardown. */
    ZSTD_DStream *d = ZSTD_createDStream();
    char *ibuf, *obuf;
    ZSTD_inBuffer zin;
    int ok = 1, done = 0;

    if (!d) return 0;
    ibuf = (char *)malloc(DEC_IN);
    obuf = (char *)malloc(DEC_OUT);
    if (ibuf == NULL || obuf == NULL) {
        free(ibuf);
        free(obuf);
        ZSTD_freeDStream(d);
        return 0;
    }
    zin.src = ibuf;
    zin.size = 0;
    zin.pos = 0;

    while (ok && !done) {
        ZSTD_outBuffer zout;
        size_t r;
        if (zin.pos == zin.size) {
            zin.size = fread(ibuf, 1, DEC_IN, in);
            zin.pos = 0;
            if (zin.size == 0) {
                ok = 0;
                break;
            }
        }
        zout.dst = obuf;
        zout.size = DEC_OUT;
        zout.pos = 0;
        r = ZSTD_decompressStream(d, &zout, &zin);
        if (ZSTD_isError(r)) ok = 0;
        if (zout.pos > 0 && fwrite(obuf, 1, zout.pos, out) != zout.pos) ok = 0;
        if (r == 0) done = 1; /* a frame ended cleanly */
    }
    ZSTD_freeDStream(d);
    free(ibuf);
    free(obuf);
    return ok && done;
}

/* ------------------------------------------------------------------
 * zip, through miniz
 * --------------------------------------------------------------- */

/* zip_sink -- miniz's write callback: n bytes of buf to the FILE in ctx.
 * Returns n, or 0 on a failed write. */
static size_t zip_sink(void *ctx, mz_uint64 ofs, const void *buf, size_t n) {
    (void)ofs;
    return fwrite(buf, 1, n, (FILE *)ctx) == n ? n : 0;
}

/* extract_zip -- every member of the zip at path into o->dest_dir, Unix
 * modes and symlinks kept. Returns 0 when it cannot be read or a member
 * cannot be written. */
static int extract_zip(const OsrExtract *o, const char *path) {
    /* Over 40 lines: a zip member is a directory, a symlink or a file. */
    mz_zip_archive z;
    mz_uint i, n;
    int ok = 1;

    memset(&z, 0, sizeof(z));
    if (!mz_zip_reader_init_file(&z, path, 0)) {
        osr_warnf("archive: %s is not a readable zip", path);
        return 0;
    }
    n = mz_zip_reader_get_num_files(&z);
    for (i = 0; i < n && ok; i++) {
        mz_zip_archive_file_stat st;
        char dest[OSR_PATH_MAX];
        FILE *out;
        long mode;

        if (!mz_zip_reader_file_stat(&z, i, &st)) {
            ok = 0;
            break;
        }
        if (!safe_dest(o, st.m_filename, dest, sizeof(dest))) continue;
        if (mz_zip_reader_is_file_a_directory(&z, i)) {
            make_dir_member(dest, 0755);
            continue;
        }
        /* A zip written on Unix keeps the mode in the top 16 bits of the
         * external attributes; one written on Windows has none, so 0644. */
        mode = (long)((st.m_external_attr >> 16) & 0777);
        if (mode == 0) mode = 0644;
        /* A symlink is a member whose body is the target and whose file-type
         * bits say S_IFLNK. */
        if (((st.m_external_attr >> 16) & 0xf000) == 0xa000
            && st.m_uncomp_size > 0 && st.m_uncomp_size < OSR_PATH_MAX) {
            char target[OSR_PATH_MAX];
            size_t got = (size_t)st.m_uncomp_size;
            if (mz_zip_reader_extract_to_mem(&z, i, target, got, 0)) {
                target[got] = '\0';
                make_symlink(target, dest);
                continue;
            }
        }
        out = open_member(dest);
        if (out == NULL) {
            ok = 0;
            break;
        }
        if (!mz_zip_reader_extract_to_callback(&z, i, zip_sink, out, 0)) {
            osr_warnf("archive: cannot unpack %s", st.m_filename);
            ok = 0;
        }
        fclose(out);
        /* No mtime: miniz is built with MINIZ_NO_TIME, so there is none. */
        if (ok) apply_mode(dest, mode);
    }
    mz_zip_reader_end(&z);
    return ok;
}

/* ------------------------------------------------------------------
 * 7z, through the LZMA SDK
 * --------------------------------------------------------------- */

/* utf16_to_utf8 -- the n UTF-16 units of src (stopping at a 0) into out as
 * NUL-terminated UTF-8, surrogate pairs joined; a character that would not
 * fit in out_sz ends the conversion. 7z keeps names as UTF-16. */
static void utf16_to_utf8(const UInt16 *src, size_t n, char *out,
                          size_t out_sz) {
    size_t i, w = 0;
    for (i = 0; i < n && src[i] != 0; i++) {
        unsigned long c = src[i];
        if (c >= 0xd800 && c <= 0xdbff && i + 1 < n && src[i + 1] >= 0xdc00
            && src[i + 1] <= 0xdfff) {
            c = 0x10000 + ((c - 0xd800) << 10) + (src[i + 1] - 0xdc00);
            i++;
        }
        if (c < 0x80) {
            if (w + 2 > out_sz) break;
            out[w++] = (char)c;
        } else if (c < 0x800) {
            if (w + 3 > out_sz) break;
            out[w++] = (char)(0xc0 | (c >> 6));
            out[w++] = (char)(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            if (w + 4 > out_sz) break;
            out[w++] = (char)(0xe0 | (c >> 12));
            out[w++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[w++] = (char)(0x80 | (c & 0x3f));
        } else {
            if (w + 5 > out_sz) break;
            out[w++] = (char)(0xf0 | (c >> 18));
            out[w++] = (char)(0x80 | ((c >> 12) & 0x3f));
            out[w++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[w++] = (char)(0x80 | (c & 0x3f));
        }
    }
    out[w] = '\0';
}

/* extract_7z -- every member of the 7z at path into o->dest_dir, Unix modes
 * and symlinks kept. Returns 0 when it cannot be read or a member cannot be
 * unpacked or written. */
static int extract_7z(const OsrExtract *o, const char *path) {
    /* Over 40 lines: opening the SDK's stream stack, then a member is a
     * directory, a symlink or a file. */
    CFileInStream fs;
    CLookToRead2 look;
    CSzArEx db;
    UInt32 i, blockIndex = 0xFFFFFFFF;
    Byte *outBuf = NULL;
    size_t outBufSize = 0;
    UInt16 *namebuf = NULL;
    size_t namecap = 0;
    int ok = 1;

    if (InFile_Open(&fs.file, path) != 0) {
        osr_warnf("archive: cannot open %s", path);
        return 0;
    }
    FileInStream_CreateVTable(&fs);
    LookToRead2_CreateVTable(&look, False);
    look.buf = (Byte *)malloc(DEC_IN);
    if (look.buf == NULL) {
        File_Close(&fs.file);
        return 0;
    }
    look.bufSize = DEC_IN;
    look.realStream = &fs.vt;
    LookToRead2_INIT(&look);

    crc_tables_once();
    SzArEx_Init(&db);
    if (SzArEx_Open(&db, &look.vt, &g_Alloc, &g_Alloc) != SZ_OK) {
        osr_warnf("archive: %s is not a readable 7z", path);
        ok = 0;
    }

    for (i = 0; ok && i < db.NumFiles; i++) {
        size_t len = SzArEx_GetFileNameUtf16(&db, i, NULL);
        char name[OSR_PATH_MAX];
        char dest[OSR_PATH_MAX];
        size_t offset = 0, processed = 0;
        FILE *out;

        if (len > namecap) {
            UInt16 *p = (UInt16 *)realloc(namebuf, len * sizeof(UInt16));
            if (p == NULL) {
                ok = 0;
                break;
            }
            namebuf = p;
            namecap = len;
        }
        SzArEx_GetFileNameUtf16(&db, i, namebuf);
        utf16_to_utf8(namebuf, len, name, sizeof(name));
        if (!safe_dest(o, name, dest, sizeof(dest))) continue;
        if (SzArEx_IsDir(&db, i)) {
            make_dir_member(dest, 0755);
            continue;
        }
        if (SzArEx_Extract(&db, &look.vt, i, &blockIndex, &outBuf, &outBufSize,
                           &offset, &processed, &g_Alloc, &g_Alloc)
            != SZ_OK) {
            osr_warnf("archive: cannot unpack %s", name);
            ok = 0;
            break;
        }
        /* As in a zip: the body is the target, marked by the Unix file-type
         * bits in Attribs. */
        if (SzBitWithVals_Check(&db.Attribs, i) && (db.Attribs.Vals[i] & 0x8000)
            && ((db.Attribs.Vals[i] >> 16) & 0xf000) == 0xa000 && processed > 0
            && processed < OSR_PATH_MAX) {
            char target[OSR_PATH_MAX];
            memcpy(target, outBuf + offset, processed);
            target[processed] = '\0';
            make_symlink(target, dest);
            continue;
        }
        out = open_member(dest);
        if (out == NULL) {
            ok = 0;
            break;
        }
        if (processed > 0
            && fwrite(outBuf + offset, 1, processed, out) != processed)
            ok = 0;
        fclose(out);
        /* Bit 0x8000 says the high 16 bits of the Windows attributes hold a
         * Unix mode. */
        if (ok && SzBitWithVals_Check(&db.Attribs, i)) {
            UInt32 attr = db.Attribs.Vals[i];
            if (attr & 0x8000) apply_mode(dest, (long)((attr >> 16) & 0777));
        }
    }

    ISzAlloc_Free(&g_Alloc, outBuf);
    SzArEx_Free(&db, &g_Alloc);
    free(look.buf);
    free(namebuf);
    File_Close(&fs.file);
    return ok;
}

/* ------------------------------------------------------------------
 * RAR, through lib/rar_shim.c
 * --------------------------------------------------------------- */

/* extract_rar -- every unencrypted member of the RAR at path into
 * o->dest_dir; an encrypted one is warned about and skipped. Returns 0 when
 * it cannot be read or a member cannot be written. */
static int extract_rar(const OsrExtract *o, const char *path) {
    /* Over 40 lines: a RAR member is a directory, a symlink or a file. */
    OsrRar *r = osr_rar_open(path);
    OsrRarEntry e;
    int rc, ok = 1;

    if (!r) {
        osr_warnf("archive: cannot open %s", path);
        return 0;
    }
    while (ok && (rc = osr_rar_next(r, &e)) > 0) {
        char dest[OSR_PATH_MAX];
        FILE *out;
        const void *buf;
        size_t len;
        int64_t off;

        if (e.encrypted) {
            osr_warnf("archive: %s is encrypted, skipping %s", path, e.name);
            continue;
        }
        if (!safe_dest(o, e.name, dest, sizeof(dest))) continue;
        if (e.kind == OSR_RAR_DIR) {
            make_dir_member(dest, e.mode ? e.mode : 0755);
            continue;
        }
        if (e.kind == OSR_RAR_SYMLINK) {
            make_symlink(e.symlink, dest);
            continue;
        }
        if (e.kind != OSR_RAR_FILE) continue;
        out = open_member(dest);
        if (out == NULL) {
            ok = 0;
            break;
        }
        /* A sparse member's blocks have gaps: each says where it belongs. */
        while ((rc = osr_rar_read(r, &buf, &len, &off)) > 0) {
            if (fseek(out, (long)off, SEEK_SET) != 0
                || fwrite(buf, 1, len, out) != len) {
                ok = 0;
                break;
            }
        }
        if (rc < 0) {
            osr_warnf("archive: %s: %s", e.name, osr_rar_error(r));
            ok = 0;
        }
        fclose(out);
        if (ok) apply_mode(dest, e.mode);
    }
    if (rc < 0) {
        osr_warnf("archive: %s: %s", path, osr_rar_error(r));
        ok = 0;
    }
    osr_rar_close(r);
    return ok;
}

#endif /* OSR_HAVE_ARCHIVE */

/* ------------------------------------------------------------------
 * the ladder
 * --------------------------------------------------------------- */

static int extract_vendored(const OsrExtract *o, int fmt, int depth);

/* extract_stream -- a tar or ar archive (fmt) at o->archive, through the
 * plain-C readers. */
static int extract_stream(const OsrExtract *o, int fmt) {
    FILE *f;
    int ok;

    f = fopen(o->archive, "rb");
    if (f == NULL) {
        osr_warnf("archive: cannot open %s", o->archive);
        return 0;
    }
    ok = (fmt == FMT_TAR) ? extract_tar(o, f) : extract_ar(o, f);
    fclose(f);
    return ok;
}

#ifdef OSR_HAVE_ARCHIVE

/* tmp_name -- out set to a scratch path under osr_tmpdir(), tagged with the
 * pid and depth so two runs and two layers cannot collide. */
static int tmp_name(char *out, unsigned long out_sz, int depth) {
    char base[64];
    sprintf(base, "osr-ax-%ld-%d", osr_pid(), depth);
    return osr_path_join(out, out_sz, osr_tmpdir(), base);
}

/* decode_to -- decompress the fmt stream at archive into the file tmp.
 * Returns 0, warned, when it cannot. */
static int decode_to(const char *archive, int fmt, const char *tmp) {
    FILE *in, *out;
    int ok;

    in = fopen(archive, "rb");
    if (in == NULL) {
        osr_warnf("archive: cannot open %s", archive);
        return 0;
    }
    out = fopen(tmp, "wb");
    if (out == NULL) {
        fclose(in);
        osr_warnf("archive: cannot write %s", tmp);
        return 0;
    }
    switch (fmt) {
    case FMT_GZIP: ok = decode_gzip(in, out); break;
    case FMT_BZIP2: ok = decode_bzip2(in, out); break;
    case FMT_XZ: ok = decode_xz(in, out); break;
    case FMT_ZSTD: ok = decode_zstd(in, out); break;
    default: ok = 0; break;
    }
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    if (!ok) osr_warnf("archive: cannot decompress %s", archive);
    return ok;
}

/* extract_plain -- the decompressed file tmp as a member named after
 * o->archive minus its last suffix (`foo.txt.gz` gives `foo.txt`, as gunzip
 * does). Returns 0 when it cannot be written. */
static int extract_plain(const OsrExtract *o, const char *tmp) {
    char name[OSR_PATH_MAX];
    char dest[OSR_PATH_MAX];
    char buf[16384];
    char *dot;
    size_t n;
    FILE *in, *out;
    int ok = 1;

    if (!osr_copy_bounded(name, sizeof(name), osr_basename(o->archive)))
        return 0;
    dot = strrchr(name, '.');
    if (dot != NULL && dot != name) *dot = '\0';
    if (!safe_dest(o, name, dest, sizeof(dest))) return 0;

    in = fopen(tmp, "rb");
    if (in == NULL) return 0;
    out = open_member(dest);
    if (out == NULL) {
        fclose(in);
        return 0;
    }
    while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0)
        ok = fwrite(buf, 1, n, out) == n;
    fclose(out);
    fclose(in);
    return ok;
}

/* extract_compressed -- a compressed stream holds one file: decode it to a
 * scratch file, then extract that as the archive it is (a .tar.gz is a tar)
 * or, when it is none, as the payload itself. depth counts the layers. */
static int extract_compressed(const OsrExtract *o, int fmt, int depth) {
    char tmp[OSR_PATH_MAX];
    int inner, ok;

    if (depth >= MAX_DEPTH) {
        osr_warnf("archive: %s is nested too deeply", o->archive);
        return 0;
    }
    if (!tmp_name(tmp, sizeof(tmp), depth)) return 0;
    ok = decode_to(o->archive, fmt, tmp);
    if (ok) {
        inner = sniff_file(tmp);
        if (inner != FMT_UNKNOWN) {
            OsrExtract inner_o = *o;
            inner_o.archive = tmp;
            ok = extract_vendored(&inner_o, inner, depth + 1);
        } else {
            ok = extract_plain(o, tmp);
        }
    }
    remove(tmp);
    return ok;
}

/* extract_vendored -- o->archive, already sniffed as fmt, through the
 * vendored readers. depth counts the compression layers unwrapped so far. */
static int extract_vendored(const OsrExtract *o, int fmt, int depth) {
    switch (fmt) {
    case FMT_ZIP: return extract_zip(o, o->archive);
    case FMT_7Z: return extract_7z(o, o->archive);
    case FMT_RAR: return extract_rar(o, o->archive);
    case FMT_GZIP:
    case FMT_BZIP2:
    case FMT_XZ:
    case FMT_ZSTD: return extract_compressed(o, fmt, depth);
    case FMT_TAR:
    case FMT_AR: return extract_stream(o, fmt);
    default:
        osr_warnf("archive: %s is in no format this program reads", o->archive);
        return 0;
    }
}

#else /* !OSR_HAVE_ARCHIVE */

/* extract_vendored -- the NOB_ARCHIVE=0 build: tar and ar only, the readers
 * that need no vendored decoder (as lib/tls.c drops to the system TLS). A
 * shipped build never takes this branch. */
static int extract_vendored(const OsrExtract *o, int fmt, int depth) {
    (void)depth;
    if (fmt != FMT_TAR && fmt != FMT_AR) {
        osr_warnf(
            "archive: no built-in extractor for %s (built with NOB_ARCHIVE=0)",
            o->archive);
        return 0;
    }
    return extract_stream(o, fmt);
}

#endif /* OSR_HAVE_ARCHIVE */

/* tar_tool -- "tar", else "bsdtar", else NULL when neither is on PATH. */
static const char *tar_tool(void) {
    if (osr_have_cmd("tar")) return "tar";
    return osr_have_cmd("bsdtar") ? "bsdtar" : NULL;
}

/* system_tool -- extract with the system's own tool when there is one for
 * fmt: tar for tar and every compression it reads itself, unzip for zip (but
 * not with strip_components, which it lacks). Returns 1 when the tool ran
 * and succeeded; 0 leaves the vendored path to try. */
static int system_tool(const OsrExtract *o, int fmt) {
    /* Over 40 lines: picking the tool, then each tool's argv. */
    char *argv[10];
    char strip[32];
    int n = 0;
    const char *tool;
    const char *dot;

    switch (fmt) {
    case FMT_TAR:
    case FMT_GZIP:
    case FMT_BZIP2:
    case FMT_XZ:
    case FMT_ZSTD: tool = tar_tool(); break;
    case FMT_ZIP: tool = osr_have_cmd("unzip") ? "unzip" : NULL; break;
    case FMT_UNKNOWN:
        /* No magic matched, yet tar reads .Z, .lz and .lzo: hand it to the
         * tool the extension names and let that report its own failure. */
        dot = strrchr(o->archive, '.');
        if (dot != NULL && strcmp(dot, ".zip") == 0)
            tool = osr_have_cmd("unzip") ? "unzip" : NULL;
        else
            tool = tar_tool();
        break;
    default: tool = NULL; break; /* 7z, RAR and ar: vendored only */
    }
    if (tool == NULL) return 0;
    if (strcmp(tool, "unzip") == 0 && o->strip_components > 0) return 0;

    argv[n++] = (char *)tool;
    if (strcmp(tool, "unzip") == 0) {
        if (o->quiet) argv[n++] = (char *)"-q";
        argv[n++] = (char *)"-o";
        argv[n++] = (char *)o->archive;
        argv[n++] = (char *)"-d";
        argv[n++] = (char *)o->dest_dir;
    } else {
        argv[n++] = (char *)"-xf";
        argv[n++] = (char *)o->archive;
        argv[n++] = (char *)"-C";
        argv[n++] = (char *)o->dest_dir;
        if (o->strip_components > 0) {
            sprintf(strip, "--strip-components=%d", o->strip_components);
            argv[n++] = strip;
        }
    }
    argv[n] = NULL;

    if (o->as_user)
        return (o->quiet ? osr_run_user_quiet(argv) : osr_run_user(argv)) == 0;
    return (o->as_root ? osr_run_root(argv) : osr_run(argv)) == 0;
}

int osr_extract(const OsrExtract *o) {
    int fmt;

    if (o == NULL || o->archive == NULL || o->dest_dir == NULL) return 0;
    if (!dir_exists(o->dest_dir)) {
        /* A root destination (/usr/local/<tree>) needs root to create when
         * the rice runs unescalated. */
        if (o->as_root) {
            char *mk[4];
            mk[0] = (char *)"mkdir";
            mk[1] = (char *)"-p";
            mk[2] = (char *)o->dest_dir;
            mk[3] = NULL;
            (void)osr_run_root_quiet(mk);
        } else if (!osr_mkdir_parents(o->dest_dir)) {
            osr_warnf("archive: cannot create %s", o->dest_dir);
            return 0;
        }
    }

    fmt = sniff_file(o->archive);
    if (o->allow_system && system_tool(o, fmt)) return 1;
    if (fmt == FMT_UNKNOWN) {
        osr_warnf("archive: %s is in no format this program reads", o->archive);
        return 0;
    }
    if (o->as_root)
        osr_warnf("archive: unpacking %s without root -- no system tool for it",
                  o->archive);
    if (!extract_vendored(o, fmt, 0)) return 0;
    if (o->as_user) (void)osr_chown_r(NULL, o->dest_dir);
    return 1;
}
