/* lib/migrate.c -- migrations of seeded layers. See lib/migrate.h.
 *
 * C89, and portable: there is no <unistd.h> here to keep it off the Windows
 * side of core_srcs, since MSVC ships no such header at all.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "module.h"

#include "cmds.h"
#include "migrate.h"

/* file_matches -- `grep -qE <ere> <file> 2>/dev/null`. grep itself, not an
 * in-process matcher: the patterns are grep EREs, and a second engine would
 * read [[:space:]] or a bare brace differently on exactly the edge cases. */
static int file_matches(const char *file, const char *ere) {
    char *argv[5];
    argv[0] = (char *)"grep";
    argv[1] = (char *)"-qE";
    argv[2] = (char *)ere;
    argv[3] = (char *)file;
    argv[4] = NULL;
    return osr_run_quiet(argv) == 0;
}

/* backup_once -- copy file to <file>.pre-migrate unless that exists: a second
 * migration must not overwrite the copy of the pre-migration state. */
static void backup_once(const char *file) {
    Str bak;
    char *argv[4];

    str_init(&bak);
    str_addzz(&bak, file, ".pre-migrate", (const char *)NULL);
    if (!file_exists(str_text(&bak))) {
        argv[0] = (char *)"cp";
        argv[1] = (char *)file;
        argv[2] = (char *)str_text(&bak);
        argv[3] = NULL;
        (void)osr_run_user(argv);
    }
    str_free(&bak);
}

int osr_migrate_append(const char *file, const char *detect_ere,
                       const char *label, const char *text) {
    Str payload;

    if (!file_exists(file) || file_matches(file, detect_ere)) return 1;

    backup_once(file);
    str_init(&payload);
    str_addzz(&payload, "\n", text, (const char *)NULL);
    if (osr_append_user(file, str_text(&payload)))
        osr_infof("migrated %s: %s", osr_basename(file), label);
    str_free(&payload);
    return 1;
}

/* norm -- buf with every line newline-terminated into out, so a file or region
 * without a trailing newline compares equal to one with it. */
static void norm(Str *out, const char *buf, size_t len) {
    size_t pos = 0;
    Line line;
    while (next_line(buf, len, &pos, &line)) {
        str_add(out, line.start, line.len);
        str_addc(out, '\n');
    }
}

/* find_sub -- the offset of needle in hay, -1 when absent or empty (an empty
 * needle must not match at the top of the file). Over a byte count, not
 * strstr: a stray NUL in the file must not end the search. */
static long find_sub(const Str *hay, const Str *needle) {
    size_t i;
    if (needle->len == 0 || needle->len > hay->len) return -1;
    for (i = 0; i + needle->len <= hay->len; i++) {
        if (memcmp(str_text(hay) + i, str_text(needle), needle->len) == 0)
            return (long)i;
    }
    return -1;
}

int osr_migrate_replace(const char *file, const char *label, const char *old,
                        const char *new_text) {
    char *buf;
    size_t len = 0;
    Str body;
    Str needle;
    Str repl;
    Str out;
    long at;
    int ok = 0;

    buf = slurp(file, &len);
    if (buf == NULL) return 0;

    str_initv(&body, &needle, &repl, &out, (Str *)NULL);
    norm(&body, buf, len);
    norm(&needle, old, strlen(old));
    norm(&repl, new_text, strlen(new_text));
    free(buf);

    at = find_sub(&body, &needle);
    /* A NUL would cut the text osr_write_user writes, and the file with it. */
    if (at >= 0 && memchr(str_text(&body), '\0', body.len) == NULL) {
        str_add(&out, str_text(&body), (size_t)at);
        str_add(&out, str_text(&repl), repl.len);
        str_add(&out, str_text(&body) + (size_t)at + needle.len,
                body.len - (size_t)at - needle.len);
        backup_once(file);
        ok = osr_write_user(file, str_text(&out));
        if (ok) osr_infof("migrated %s: %s", osr_basename(file), label);
    }

    str_freev(&body, &needle, &repl, &out, (Str *)NULL);
    return ok;
}

int osr_migrate_stale(const char *file, const char *detect_ere,
                      const char *what) {
    Str pat;
    int hit;

    if (!file_exists(file)) return 1;

    str_init(&pat);
    str_addzz(&pat, "^[[:space:]]*[^#[:space:]].*(", detect_ere, ")",
              (const char *)NULL);
    hit = file_matches(file, str_text(&pat));
    str_free(&pat);

    if (hit)
        osr_warnf(
            "%s still has %s, edited so it cannot be patched automatically"
            " - see config/zsh/rc.d/ in the dotfiles repo for the current version",
            file, what);
    return 1;
}

/* read_all -- append everything left on f to out. */
static void read_all(Str *out, FILE *f) {
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) str_add(out, chunk, n);
}

/* migrate_usage -- print the usage to stderr; returns 2. */
static int migrate_usage(void) {
    fputs("usage: osr migrate <subcommand> [args]\n\n", stderr);
    fputs(
        "  append <file> <ere> <label>          append stdin unless <ere> matches\n",
        stderr);
    fputs("  replace <file> <label> <old> <new>   swap an exact region\n",
          stderr);
    fputs(
        "  stale <file> <ere> <what>            warn about an unpatchable legacy\n",
        stderr);
    return 2;
}

int osr_migrate_main(int argc, char **argv) {
    if (argc < 2) return migrate_usage();

    if (strcmp(argv[1], "append") == 0 && argc == 5) {
        Str text;
        str_init(&text);
        read_all(&text, stdin);
        (void)osr_migrate_append(argv[2], argv[3], argv[4], str_text(&text));
        str_free(&text);
        return 0;
    }
    if (strcmp(argv[1], "replace") == 0 && argc == 6)
        return osr_migrate_replace(argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;
    if (strcmp(argv[1], "stale") == 0 && argc == 5)
        return osr_migrate_stale(argv[2], argv[3], argv[4]) ? 0 : 1;

    return migrate_usage();
}
