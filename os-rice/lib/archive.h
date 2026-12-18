/* lib/archive.h -- opening an archive without the system's help.
 *
 * On the tiers this repo targets (Windows XP, a minimal POSIX box) there may
 * be no `tar`, `unzip` or Expand-Archive at all, so the binary carries its
 * own decoders (thirdparty/lzmasdk.h, miniz.h, bzip2.h, zstd.h, rar.h) and
 * this is the one door to them. osr_extract still prefers the system tool;
 * the vendored path runs when that tool is missing or fails.
 *
 * Formats read: tar (ustar, GNU long names, pax), gzip, bzip2, xz, zstd,
 * zip, 7z, RAR 3 and 5, and the `!<arch>` container a .deb is. Decode only:
 * nothing here writes an archive.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_ARCHIVE_H
#define OSR_ARCHIVE_H

/* One extraction. Fill it through osr_extract_init, then set what differs
 * (CODE_STYLE.md, "Structures and initialization"). */
typedef struct {
    const char *archive;  /* the file to open; required */
    const char *dest_dir; /* where members land; required, created if absent */
    int strip_components; /* drop this many leading path components */
    int as_root;          /* write with root privilege */
    int as_user;          /* write as OSR_USER: members land under the riced
                           * user's home, so root-owned files there would be
                           * files that user cannot later replace (§8) */
    int quiet;            /* no per-archive progress line */
    int allow_system;     /* 0 forces the vendored path; the tests use it */
} OsrExtract;

/* osr_extract_init -- set *o to the defaults: no archive or dest_dir, no
 * stripping, this process's identity, progress shown, system tools allowed.
 * A NULL o is ignored. */
void osr_extract_init(OsrExtract *o);

/* osr_extract -- unpack o->archive into o->dest_dir (created if absent):
 * the system tar or unzip first, else the vendored readers, every member
 * name refused that would land outside dest_dir. Returns 1 on success, 0 on
 * failure, already reported through osr_warnf. */
int osr_extract(const OsrExtract *o);

/* osr_archive_format -- the format of path, sniffed from its magic bytes
 * rather than its name: "tar", "gzip", "bzip2", "xz", "zstd", "zip", "7z",
 * "rar", "ar", or "" when nothing matched or path is NULL. A compressed
 * stream reads as its compression ("gzip"), not as what is inside it. */
const char *osr_archive_format(const char *path);

#endif /* OSR_ARCHIVE_H */
