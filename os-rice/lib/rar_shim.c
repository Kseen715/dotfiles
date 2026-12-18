/* lib/rar_shim.c -- see lib/rar_shim.h.
 *
 * libarchive's two RAR readers are welded to libarchive's read stack. Rather
 * than vendor that stack (the filter chain, the iconv-based entry object, the
 * write-to-disk half), this file is the stack, cut down to what the readers
 * call: build thirdparty/rar.h on its own and `nm -u` lists exactly the names
 * defined below. Three pieces:
 *
 *   1. A buffered reader over a FILE * behind __archive_read_ahead /
 *      _consume / _seek, with libarchive's contract: ahead() returns a
 *      pointer to at least `min` contiguous bytes or NULL, valid until the
 *      next call.
 *   2. struct archive_entry, ours. Upstream's pulls in libarchive's whole
 *      locale layer; the readers only set fields, and lib/archive.c reads a
 *      handful back.
 *   3. The string-conversion object the RAR3 reader tags member names with,
 *      and the one real conversion, UTF-16BE to UTF-8.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#include "rar_shim.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../thirdparty/rar.h"

#define RAR_BUF_MIN (64 * 1024)

/* ------------------------------------------------------------------ *
 * struct archive_entry
 * ------------------------------------------------------------------ */

/* Every name is UTF-8 by the time it is stored (RAR3's UTF-16BE is converted
 * below, RAR5 stores UTF-8), so one string per field is enough where upstream
 * keeps three encodings. */
struct archive_entry {
    char *pathname;
    char *symlink;
    char *hardlink;
    char *uname;
    char *gname;
    int64_t size;
    int64_t uid, gid;
    time_t mtime, atime, ctime;
    long mtime_ns, atime_ns, ctime_ns;
    mode_t mode; /* permission bits and type bits together */
    int symlink_type;
    char data_encrypted;
    char metadata_encrypted;
};

/* set_str -- replace *slot with a malloc'd copy of len bytes of s, or with
 * NULL when s is NULL. Out of memory keeps the old value. */
static void set_str(char **slot, const char *s, size_t len) {
    char *n = NULL;
    if (s != NULL) {
        n = (char *)malloc(len + 1);
        if (n == NULL) return;
        memcpy(n, s, len);
        n[len] = '\0';
    }
    free(*slot);
    *slot = n;
}

/* set_cstr -- set_str over a NUL-terminated s. */
static void set_cstr(char **slot, const char *s) {
    set_str(slot, s, s == NULL ? 0 : strlen(s));
}

/* archive_entry_new -- a zeroed entry, NULL when out of memory. */
struct archive_entry *archive_entry_new(void) {
    return (struct archive_entry *)calloc(1, sizeof(struct archive_entry));
}

/* archive_entry_clear -- free e's strings and zero it; returns e. */
struct archive_entry *archive_entry_clear(struct archive_entry *e) {
    if (e == NULL) return NULL;
    free(e->pathname);
    free(e->symlink);
    free(e->hardlink);
    free(e->uname);
    free(e->gname);
    memset(e, 0, sizeof(*e));
    return e;
}

/* archive_entry_free -- clear and free e; NULL is a no-op. */
void archive_entry_free(struct archive_entry *e) {
    if (e == NULL) return;
    archive_entry_clear(e);
    free(e);
}

/* archive_entry_set_size -- the member's size in bytes. */
void archive_entry_set_size(struct archive_entry *e, la_int64_t v) {
    e->size = v;
}

/* archive_entry_set_uid -- the member's owner id. */
void archive_entry_set_uid(struct archive_entry *e, la_int64_t v) {
    e->uid = v;
}

/* archive_entry_set_gid -- the member's group id. */
void archive_entry_set_gid(struct archive_entry *e, la_int64_t v) {
    e->gid = v;
}

/* archive_entry_set_uname -- a copy of the owner's name. */
void archive_entry_set_uname(struct archive_entry *e, const char *s) {
    set_cstr(&e->uname, s);
}

/* archive_entry_set_gname -- a copy of the group's name. */
void archive_entry_set_gname(struct archive_entry *e, const char *s) {
    set_cstr(&e->gname, s);
}

/* archive_entry_set_symlink_type -- whether a symlink names a file or a
 * directory (a Windows distinction). */
void archive_entry_set_symlink_type(struct archive_entry *e, int t) {
    e->symlink_type = t;
}

/* archive_entry_set_is_data_encrypted -- the member's contents are
 * encrypted. */
void archive_entry_set_is_data_encrypted(struct archive_entry *e, char c) {
    e->data_encrypted = c;
}

/* archive_entry_set_is_metadata_encrypted -- the member's header is
 * encrypted. */
void archive_entry_set_is_metadata_encrypted(struct archive_entry *e, char c) {
    e->metadata_encrypted = c;
}

/* archive_entry_set_mode -- the permission and type bits together. */
void archive_entry_set_mode(struct archive_entry *e, __LA_MODE_T m) {
    e->mode = m;
}

/* archive_entry_set_filetype -- replace only the type bits, as upstream's
 * does. */
void archive_entry_set_filetype(struct archive_entry *e, unsigned int t) {
    e->mode = (mode_t)((e->mode & ~AE_IFMT) | (t & AE_IFMT));
}

/* archive_entry_set_mtime -- the modification time, seconds and nanos. */
void archive_entry_set_mtime(struct archive_entry *e, __LA_TIME_T t, long ns) {
    e->mtime = (time_t)t;
    e->mtime_ns = ns;
}

/* archive_entry_set_atime -- the access time, seconds and nanos. */
void archive_entry_set_atime(struct archive_entry *e, __LA_TIME_T t, long ns) {
    e->atime = (time_t)t;
    e->atime_ns = ns;
}

/* archive_entry_set_ctime -- the change time, seconds and nanos. */
void archive_entry_set_ctime(struct archive_entry *e, __LA_TIME_T t, long ns) {
    e->ctime = (time_t)t;
    e->ctime_ns = ns;
}

/* archive_entry_pathname_utf8 -- the stored name, owned by e. */
const char *archive_entry_pathname_utf8(struct archive_entry *e) {
    return e->pathname;
}

/* archive_entry_update_pathname_utf8 -- a copy of s as the name; 1. */
int archive_entry_update_pathname_utf8(struct archive_entry *e, const char *s) {
    set_cstr(&e->pathname, s);
    return 1;
}

/* archive_entry_update_symlink_utf8 -- a copy of s as the link target; 1. */
int archive_entry_update_symlink_utf8(struct archive_entry *e, const char *s) {
    set_cstr(&e->symlink, s);
    return 1;
}

/* archive_entry_update_hardlink_utf8 -- a copy of s as the hard link's
 * target; 1. */
int archive_entry_update_hardlink_utf8(struct archive_entry *e, const char *s) {
    set_cstr(&e->hardlink, s);
    return 1;
}

/* archive_entry_copy_fflags_text -- BSD file flags, ignored: RAR carries none
 * an extract needs. NULL is upstream's "parsed it all". */
const char *archive_entry_copy_fflags_text(struct archive_entry *e,
                                           const char *s) {
    (void)e;
    (void)s;
    return NULL;
}

/* ------------------------------------------------------------------ *
 * string conversion
 * ------------------------------------------------------------------ */

/* Only UTF-16BE (RAR3's unicode names) needs real work. A UTF-8 name, and a
 * name with no encoding at all, is copied as bytes, which is what every other
 * reader in lib/archive.c does with a name of unknown encoding. */
struct archive_string_conv {
    const char *name;
    int utf16be;
};

static struct archive_string_conv sconv_utf8 = { "UTF-8", 0 };
static struct archive_string_conv sconv_utf16be = { "UTF-16BE", 1 };

/* archive_string_conversion_from_charset -- the UTF-16BE converter for that
 * charset, the UTF-8 byte copy for any other. Never NULL. */
struct archive_string_conv *
archive_string_conversion_from_charset(struct archive *a, const char *charset,
                                       int best_effort) {
    (void)a;
    (void)best_effort;
    if (charset != NULL && strcmp(charset, "UTF-16BE") == 0)
        return &sconv_utf16be;
    return &sconv_utf8;
}

/* archive_string_default_conversion_for_read -- NULL, "no conversion": names
 * are copied as bytes. Upstream says the same everywhere but Windows, and
 * this tree has no locale layer to say otherwise. */
struct archive_string_conv *
archive_string_default_conversion_for_read(struct archive *a) {
    (void)a;
    return NULL;
}

/* archive_string_conversion_charset_name -- sc's charset, for an error
 * message; "current locale" for NULL. */
const char *
archive_string_conversion_charset_name(struct archive_string_conv *sc) {
    return sc == NULL ? "current locale" : sc->name;
}

/* utf16be_to_utf8 -- append len bytes of UTF-16BE at p to as, as UTF-8.
 * 0, or -1 on a malformed surrogate, which the caller reports as a name it
 * could not convert rather than as a fatal error. */
static int utf16be_to_utf8(struct archive_string *as, const unsigned char *p,
                           size_t len) {
    size_t i;
    for (i = 0; i + 1 < len; i += 2) {
        unsigned long c = ((unsigned long)p[i] << 8) | p[i + 1];
        if (c >= 0xD800 && c < 0xDC00) { /* high surrogate */
            unsigned long lo;
            if (i + 3 >= len) return -1;
            lo = ((unsigned long)p[i + 2] << 8) | p[i + 3];
            if (lo < 0xDC00 || lo >= 0xE000) return -1;
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            i += 2;
        } else if (c >= 0xDC00 && c < 0xE000) { /* stray low surrogate */
            return -1;
        }
        if (c < 0x80) {
            archive_strappend_char(as, (char)c);
        } else if (c < 0x800) {
            archive_strappend_char(as, (char)(0xC0 | (c >> 6)));
            archive_strappend_char(as, (char)(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            archive_strappend_char(as, (char)(0xE0 | (c >> 12)));
            archive_strappend_char(as, (char)(0x80 | ((c >> 6) & 0x3F)));
            archive_strappend_char(as, (char)(0x80 | (c & 0x3F)));
        } else {
            archive_strappend_char(as, (char)(0xF0 | (c >> 18)));
            archive_strappend_char(as, (char)(0x80 | ((c >> 12) & 0x3F)));
            archive_strappend_char(as, (char)(0x80 | ((c >> 6) & 0x3F)));
            archive_strappend_char(as, (char)(0x80 | (c & 0x3F)));
        }
    }
    return 0;
}

/* copy_l -- store len bytes of src in *slot, converted to UTF-8 when sc is
 * the UTF-16BE converter. 0, or -1 when it did not convert (*slot kept). */
static int copy_l(char **slot, const void *src, size_t len,
                  struct archive_string_conv *sc) {
    if (sc != NULL && sc->utf16be) {
        struct archive_string as;
        int r;
        archive_string_init(&as);
        r = utf16be_to_utf8(&as, (const unsigned char *)src, len);
        if (r == 0) set_str(slot, as.s == NULL ? "" : as.s, as.length);
        archive_string_free(&as);
        return r;
    }
    set_str(slot, (const char *)src, len);
    return 0;
}

/* _archive_entry_copy_pathname_l -- the name, in sc's encoding, stored as
 * UTF-8; -1 when it does not convert. */
int _archive_entry_copy_pathname_l(struct archive_entry *e, const char *s,
                                   size_t len, struct archive_string_conv *sc) {
    return copy_l(&e->pathname, s, len, sc);
}

/* _archive_entry_copy_symlink_l -- the link target, as the name above. */
int _archive_entry_copy_symlink_l(struct archive_entry *e, const char *s,
                                  size_t len, struct archive_string_conv *sc) {
    return copy_l(&e->symlink, s, len, sc);
}

/* ------------------------------------------------------------------ *
 * struct archive_string
 * ------------------------------------------------------------------ */

/* archive_string_ensure -- grow as to hold want bytes, doubling from 32;
 * NULL when out of memory. */
struct archive_string *archive_string_ensure(struct archive_string *as,
                                             size_t want) {
    char *p;
    size_t n;
    if (as->s != NULL && as->buffer_length >= want) return as;
    n = as->buffer_length ? as->buffer_length : 32;
    while (n < want) n *= 2;
    p = (char *)realloc(as->s, n);
    if (p == NULL) return NULL;
    as->s = p;
    as->buffer_length = n;
    return as;
}

/* archive_array_append -- append len bytes of p and a NUL; NULL when out of
 * memory. */
struct archive_string *archive_array_append(struct archive_string *as,
                                            const char *p, size_t len) {
    if (archive_string_ensure(as, as->length + len + 1) == NULL) return NULL;
    memcpy(as->s + as->length, p, len);
    as->length += len;
    as->s[as->length] = '\0';
    return as;
}

/* archive_strappend_char -- append one byte. */
struct archive_string *archive_strappend_char(struct archive_string *as,
                                              char c) {
    return archive_array_append(as, &c, 1);
}

/* archive_strncat -- append at most len bytes of p, stopping at a NUL as
 * upstream's does; a NULL p appends nothing. */
struct archive_string *archive_strncat(struct archive_string *as, const void *p,
                                       size_t len) {
    const char *s = (const char *)p;
    size_t n = 0;
    if (s == NULL) return as;
    while (n < len && s[n] != '\0') n++;
    return archive_array_append(as, s, n);
}

/* archive_strcat -- append the string p; a NULL p appends nothing. */
struct archive_string *archive_strcat(struct archive_string *as,
                                      const void *p) {
    if (p == NULL) return as;
    return archive_array_append(as, (const char *)p, strlen((const char *)p));
}

/* archive_string_free -- free as's buffer and leave it empty. */
void archive_string_free(struct archive_string *as) {
    free(as->s);
    as->s = NULL;
    as->length = 0;
    as->buffer_length = 0;
}

/* archive_string_vsprintf -- append fmt, knowing only %u, %d and %s (size
 * modifiers skipped): the sliver of printf the readers use, which is RAR5's
 * ";%zu" version suffix on a versioned member name. */
void archive_string_vsprintf(struct archive_string *as, const char *fmt,
                             va_list ap) {
    char buf[64];
    for (; *fmt != '\0'; fmt++) {
        if (*fmt != '%') {
            archive_strappend_char(as, *fmt);
            continue;
        }
        fmt++;
        while (*fmt == 'z' || *fmt == 'l') fmt++;
        switch (*fmt) {
        case 'u':
            sprintf(buf, "%lu", (unsigned long)va_arg(ap, size_t));
            archive_strcat(as, buf);
            break;
        case 'd':
            sprintf(buf, "%ld", (long)va_arg(ap, int));
            archive_strcat(as, buf);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            archive_strcat(as, s == NULL ? "(null)" : s);
            break;
        }
        case '\0': return;
        default: archive_strappend_char(as, *fmt); break;
        }
    }
}

/* archive_string_sprintf -- archive_string_vsprintf, arguments inline. */
void archive_string_sprintf(struct archive_string *as, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    archive_string_vsprintf(as, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ *
 * the read stack
 * ------------------------------------------------------------------ */

/* One archive being read: upstream's struct archive_read (verbatim in
 * thirdparty/rar.h, so the readers find the fields they expect) and our
 * buffer under it. `a` stays first: self() and archive_set_error cast to it.
 */
struct OsrRar {
    struct archive_read a;
    struct archive_read_filter filter; /* readers read a->filter->position */
    struct archive_entry *entry;

    FILE *f;
    char *buf;
    size_t cap;    /* bytes allocated in buf */
    size_t start;  /* offset in buf where the live bytes begin */
    size_t avail;  /* live bytes, from buf[start] */
    int64_t pos;   /* file offset of buf[start] */
    int64_t fsize; /* the file's size, so a header cannot ask for more */
    int eof;

    char err[512];
};

/* self -- the OsrRar around a. */
static struct OsrRar *self(struct archive_read *a) {
    return (struct OsrRar *)a;
}

/* archive_set_error -- format the reader's message into the OsrRar's err and
 * point the archive's error at it. The readers' formats are fixed text and a
 * charset name, well inside err's 512 bytes. */
void archive_set_error(struct archive *a, int number, const char *fmt, ...) {
    struct OsrRar *r = (struct OsrRar *)a; /* struct archive is first in both */
    va_list ap;
    a->archive_error_number = number;
    va_start(ap, fmt);
    vsprintf(r->err, fmt, ap);
    va_end(ap);
    a->error = r->err;
}

/* __archive_check_magic -- always ARCHIVE_OK: this file is the one caller and
 * drives the readers in the one valid order. */
int __archive_check_magic(struct archive *a, unsigned int magic,
                          unsigned int state, const char *func) {
    (void)a;
    (void)magic;
    (void)state;
    (void)func;
    return ARCHIVE_OK;
}

/* __archive_reset_read_data -- forget the data block being handed out. */
void __archive_reset_read_data(struct archive *a) {
    a->read_data_block = NULL;
    a->read_data_offset = 0;
    a->read_data_output_offset = 0;
    a->read_data_remaining = 0;
}

/* __archive_read_register_format -- a reader's callbacks into the first free
 * format slot; ARCHIVE_FATAL when none is left. */
int __archive_read_register_format(
    struct archive_read *a, void *format_data, const char *name,
    int (*bid)(struct archive_read *, int),
    int (*options)(struct archive_read *, const char *, const char *),
    int (*read_header)(struct archive_read *, struct archive_entry *),
    int (*read_data)(struct archive_read *, const void **, size_t *, int64_t *),
    int (*read_data_skip)(struct archive_read *),
    int64_t (*seek_data)(struct archive_read *, int64_t, int),
    int (*cleanup)(struct archive_read *),
    int (*format_capabilities)(struct archive_read *),
    int (*has_encrypted_entries)(struct archive_read *)) {
    size_t i;
    for (i = 0; i < sizeof(a->formats) / sizeof(a->formats[0]); i++) {
        if (a->formats[i].name != NULL) continue;
        a->formats[i].data = format_data;
        a->formats[i].name = name;
        a->formats[i].bid = bid;
        a->formats[i].options = options;
        a->formats[i].read_header = read_header;
        a->formats[i].read_data = read_data;
        a->formats[i].read_data_skip = read_data_skip;
        a->formats[i].seek_data = seek_data;
        a->formats[i].cleanup = cleanup;
        a->formats[i].format_capabilties = format_capabilities;
        a->formats[i].has_encrypted_entries = has_encrypted_entries;
        return ARCHIVE_OK;
    }
    return ARCHIVE_FATAL;
}

/* fill_to -- read until the buffer holds want bytes or the file ends; 0, or
 * -1 when out of memory. Only here do the buffered bytes move: the readers
 * keep a read-ahead's pointer across consumes (RAR3's br->next_in), and a
 * read-ahead is when they ask for a fresh one. */
static int fill_to(struct OsrRar *r, size_t want) {
    while (r->avail < want && !r->eof) {
        size_t got;
        if (r->start > 0) {
            memmove(r->buf, r->buf + r->start, r->avail);
            r->start = 0;
        }
        if (r->cap < want || r->cap - r->avail < RAR_BUF_MIN / 4) {
            size_t cap = r->cap ? r->cap : RAR_BUF_MIN;
            char *p;
            while (cap < want + RAR_BUF_MIN) cap *= 2;
            p = (char *)realloc(r->buf, cap);
            if (p == NULL) return -1;
            r->buf = p;
            r->cap = cap;
        }
        got = fread(r->buf + r->avail, 1, r->cap - r->avail, r->f);
        if (got == 0) {
            r->eof = 1;
            break;
        }
        r->avail += got;
    }
    return 0;
}

/* __archive_read_ahead -- at least min contiguous bytes, valid until the next
 * read-ahead, with *avail set to the bytes buffered. NULL at the end of the
 * file (*avail 0) or when out of memory (*avail ARCHIVE_FATAL). */
const void *__archive_read_ahead(struct archive_read *a, size_t min,
                                 ssize_t *avail) {
    struct OsrRar *r = self(a);
    /* min comes from lengths a possibly corrupt header declares: asking past
     * the end of the file is end of file, not a 2^63-byte allocation, which
     * also keeps fill_to's doubling from overflowing. */
    if ((int64_t)min > r->fsize - r->pos) {
        if (avail != NULL) *avail = 0;
        return NULL;
    }
    if (fill_to(r, min) < 0) {
        if (avail != NULL) *avail = ARCHIVE_FATAL;
        return NULL;
    }
    if (r->avail < min || (min == 0 && r->avail == 0)) {
        /* Not an error: the readers detect the end of a header this way. */
        if (avail != NULL) *avail = 0;
        return NULL;
    }
    if (avail != NULL) *avail = (ssize_t)r->avail;
    return r->buf + r->start;
}

/* __archive_read_consume -- skip request bytes, seeking past what is
 * buffered; returns how many were skipped. */
int64_t __archive_read_consume(struct archive_read *a, int64_t request) {
    struct OsrRar *r = self(a);
    int64_t done = 0;
    while (done < request) {
        int64_t n = request - done;
        if (r->avail > 0) {
            if ((int64_t)r->avail < n) n = (int64_t)r->avail;
            r->start += (size_t)n;
            r->avail -= (size_t)n;
        } else {
            /* fseek takes a long, 32 bits on Windows: a big skip goes in
             * steps. */
            if (n > 0x7fffffffL) n = 0x7fffffffL;
            if (fseek(r->f, (long)n, SEEK_CUR) != 0) break;
            r->eof = 0;
        }
        r->pos += n;
        done += n;
    }
    r->filter.position = r->pos;
    return done;
}

/* __archive_read_seek -- move to offset from whence; the new position, or
 * ARCHIVE_FATAL before 0 or past 2 GiB: fseek's long is 32 bits on Windows,
 * and unlike a consume a seek cannot go in steps. */
int64_t __archive_read_seek(struct archive_read *a, int64_t offset,
                            int whence) {
    struct OsrRar *r = self(a);
    int64_t target;
    switch (whence) {
    case SEEK_SET: target = offset; break;
    case SEEK_CUR: target = r->pos + offset; break;
    default: {
        if (fseek(r->f, 0, SEEK_END) != 0) return ARCHIVE_FATAL;
        target = (int64_t)ftell(r->f) + offset;
        break;
    }
    }
    if (target < 0 || target > 0x7fffffffL) return ARCHIVE_FATAL;
    if (target >= r->pos && target <= r->pos + (int64_t)r->avail) {
        size_t skip = (size_t)(target - r->pos);
        r->start += skip;
        r->avail -= skip;
    } else {
        if (fseek(r->f, (long)target, SEEK_SET) != 0) return ARCHIVE_FATAL;
        r->start = 0;
        r->avail = 0;
        r->eof = 0;
    }
    r->pos = target;
    r->filter.position = target;
    return target;
}

/* ------------------------------------------------------------------ *
 * what lib/archive.c calls
 * ------------------------------------------------------------------ */

/* pick_format -- let every registered reader bid on the stream from its
 * start and return the highest bidder, as libarchive's own detection does;
 * NULL when none bids. */
static struct archive_format_descriptor *pick_format(struct OsrRar *r) {
    struct archive_format_descriptor *winner = NULL;
    int best = 0, i;

    for (i = 0; i < (int)(sizeof(r->a.formats) / sizeof(r->a.formats[0]));
         i++) {
        int bid;
        if (!r->a.formats[i].bid) continue;
        r->a.format = &r->a.formats[i]; /* the bidder reads format->data */
        bid = r->a.format->bid(&r->a, best);
        __archive_read_seek(&r->a, 0, SEEK_SET);
        if (bid > best) {
            best = bid;
            winner = &r->a.formats[i];
        }
    }
    return winner;
}

OsrRar *osr_rar_open(const char *path) {
    struct OsrRar *r = (struct OsrRar *)calloc(1, sizeof(struct OsrRar));

    if (r == NULL) return NULL;
    r->f = fopen(path, "rb");
    if (r->f == NULL) {
        free(r);
        return NULL;
    }
    if (fseek(r->f, 0, SEEK_END) != 0 || (r->fsize = (int64_t)ftell(r->f)) < 0
        || fseek(r->f, 0, SEEK_SET) != 0) {
        fclose(r->f);
        free(r);
        return NULL;
    }

    r->a.archive.magic = ARCHIVE_READ_MAGIC;
    r->a.archive.state = ARCHIVE_STATE_HEADER;
    r->a.filter = &r->filter;
    r->filter.archive = &r->a;
    r->entry = archive_entry_new();
    if (r->entry == NULL
        || archive_read_support_format_rar(&r->a.archive) != ARCHIVE_OK
        || archive_read_support_format_rar5(&r->a.archive) != ARCHIVE_OK) {
        osr_rar_close((OsrRar *)r);
        return NULL;
    }

    r->a.format = pick_format(r);
    if (r->a.format == NULL) {
        osr_rar_close((OsrRar *)r);
        return NULL;
    }
    return (OsrRar *)r;
}

int osr_rar_next(OsrRar *r, OsrRarEntry *e) {
    int ret;

    if (r->a.archive.state == ARCHIVE_STATE_DATA && r->a.format->read_data_skip)
        r->a.format->read_data_skip(&r->a);

    archive_entry_clear(r->entry);
    ret = r->a.format->read_header(&r->a, r->entry);
    if (ret == ARCHIVE_EOF) return 0;
    if (ret < ARCHIVE_WARN) return -1;

    r->a.archive.state = ARCHIVE_STATE_DATA;
    memset(e, 0, sizeof(*e));
    e->name = r->entry->pathname;
    e->symlink = r->entry->symlink;
    e->mode = (long)(r->entry->mode & 07777);
    e->size = r->entry->size;
    e->encrypted = r->entry->data_encrypted || r->entry->metadata_encrypted;
    switch (r->entry->mode & AE_IFMT) {
    case AE_IFDIR: e->kind = OSR_RAR_DIR; break;
    case AE_IFLNK: e->kind = OSR_RAR_SYMLINK; break;
    case AE_IFREG: e->kind = OSR_RAR_FILE; break;
    default:
        e->kind = r->entry->symlink != NULL ? OSR_RAR_SYMLINK : OSR_RAR_OTHER;
    }
    if (e->name == NULL) {
        strcpy(r->err, "RAR member has no name");
        r->a.archive.error = r->err;
        return -1;
    }
    return 1;
}

int osr_rar_read(OsrRar *r, const void **buf, size_t *len, int64_t *offset) {
    int ret = r->a.format->read_data(&r->a, buf, len, offset);
    if (ret == ARCHIVE_EOF) return 0;
    if (ret < ARCHIVE_WARN) return -1;
    return 1;
}

const char *osr_rar_error(OsrRar *r) {
    if (r == NULL) return "out of memory";
    return r->a.archive.error != NULL ? r->a.archive.error : "RAR read failed";
}

void osr_rar_close(OsrRar *r) {
    int i;
    if (r == NULL) return;
    for (i = 0; i < (int)(sizeof(r->a.formats) / sizeof(r->a.formats[0])); i++)
        if (r->a.formats[i].cleanup) {
            r->a.format = &r->a.formats[i];
            r->a.formats[i].cleanup(&r->a);
        }
    archive_entry_free(r->entry);
    archive_string_free(&r->a.archive.error_string);
    if (r->f != NULL) fclose(r->f);
    free(r->buf);
    free(r);
}
