/* lib/build.c -- the `source:` providers: one builder per package a manager
 * cannot serve on some target, plus the toolkit they are written against.
 *
 * A builder is named by a pkgmap row (`lsd@jammy = source:provide_lsd_deb`),
 * which lib/pkg.c looks up in the registry at the bottom of this file. A
 * function rather than a URL: a builder resolves a version, picks an asset
 * per architecture, installs its own build dependencies through the same map
 * and compiles, while the map row stays logic-free.
 *
 * Idempotency belongs to the caller: lib/pkg.c probes whether the program is
 * there and enters a builder only when there is work to do, unless the
 * registry marks it as one that compares versions itself (`upgrades`).
 *
 * Three parts, in this order:
 *   1. the artifact helpers: which release asset to take and what kind of
 *      file it is. Pure string work, shared by both systems and tested on any
 *      host (test/unit_c/artifact_test.c).
 *   2. the POSIX builders. Each resolves its own version and architecture;
 *      installing is left to the system's own commands (install, make
 *      install, apt-get).
 *   3. the Windows builders and their toolkit, which write under
 *      %LOCALAPPDATA%\osr.
 *
 * A POSIX builder that fails calls osr_die: a half-installed program is not
 * something to limp on from. A Windows builder warns and returns 0, because
 * its caller in lib/pkg.c reports and carries on.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "archive.h"
#include "build.h"
#include "cmds.h"
#include "fetch.h"
#include "module.h"
#include "ui.h"

#include <stdarg.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "elevate.h"
#else
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* LOCAL_APPS_DIR -- where a builder's own .desktop entries go: XDG's default
 * data dirs include it, and no package manager writes there. */
#define LOCAL_APPS_DIR "/usr/local/share/applications"

/* Builder -- one registry row. upgrades: the builder compares the installed
 * version with the newest release itself, so a caller enters it even when the
 * command is on PATH. needs_admin: its recipe ends in a system-wide
 * installer (Windows). */
typedef struct {
    const char *name;
    int (*fn)(void);
    int upgrades;
    int needs_admin;
} Builder;

/* ===========================================================================
 * 1. the artifact helpers
 *
 * No I/O, so the rules that decide which file gets downloaded and what it is
 * can be asserted without a network, on any host.
 * ======================================================================== */

int osr_glob_match(const char *pattern, const char *text) {
    const char *p = pattern;
    const char *t = text;
    const char *star = NULL;
    const char *retry = NULL;

    while (*t != '\0') {
        if (*p == '*') {
            star = p;
            p++;
            retry = t;
        } else if (*p == *t) {
            p++;
            t++;
        } else if (star != NULL) {
            /* backtrack: let the last '*' swallow one more character */
            p = star + 1;
            retry++;
            t = retry;
        } else {
            return 0;
        }
    }

    while (*p == '*') p++;
    return *p == '\0';
}

/* ends_with_ci -- case-insensitive suffix test, without depending on a
 * platform's _stricmp in this portable half of the file. */
static int ends_with_ci(const char *text, const char *suffix) {
    unsigned long tlen = (unsigned long)strlen(text);
    unsigned long slen = (unsigned long)strlen(suffix);
    unsigned long i;

    if (slen > tlen) return 0;
    text += tlen - slen;

    for (i = 0; i < slen; i++) {
        char a = text[i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

osr_artifact_kind osr_artifact_kind_of_file(const char *filename) {
    if (ends_with_ci(filename, ".zip")) return OSR_ARTIFACT_ZIP;
    if (ends_with_ci(filename, ".msi")) return OSR_ARTIFACT_MSI;
    if (ends_with_ci(filename, ".exe")) return OSR_ARTIFACT_EXE;
    return OSR_ARTIFACT_AUTO;
}

int osr_parse_artifact_spec(const char *spec, osr_artifact_kind *kind,
                            char *args, unsigned long args_sz, char *source,
                            unsigned long source_sz) {
    /* Over 40 lines: a kind table, then the kind and its switches. */
    static const struct {
        const char *name;
        osr_artifact_kind kind;
    } kinds[] = { { "zip", OSR_ARTIFACT_ZIP },
                  { "exe", OSR_ARTIFACT_EXE },
                  { "msi", OSR_ARTIFACT_MSI },
                  { "setup", OSR_ARTIFACT_SETUP } };
    const char *colon;
    const char *comma;
    unsigned long head_len;
    unsigned long name_len;
    unsigned long i;

    *kind = OSR_ARTIFACT_AUTO;
    args[0] = '\0';
    source[0] = '\0';

    if (spec == NULL || spec[0] == '\0') return 0;

    /* A plain URL puts "https" before the first ':' and a gh source puts
     * "gh", neither of which is a kind, so an unprefixed spec falls through
     * untouched. */
    colon = strchr(spec, ':');
    if (colon != NULL) {
        head_len = (unsigned long)(colon - spec);
        comma = memchr(spec, ',', head_len);
        name_len = (comma != NULL) ? (unsigned long)(comma - spec) : head_len;

        for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            if (name_len != (unsigned long)strlen(kinds[i].name)) continue;
            if (strncmp(spec, kinds[i].name, name_len) != 0) continue;

            *kind = kinds[i].kind;

            /* `setup,/S,/NORESTART:` */
            if (comma != NULL) {
                unsigned long args_len = head_len - name_len - 1;
                if (args_len >= args_sz) return 0;
                memcpy(args, comma + 1, args_len);
                args[args_len] = '\0';
                for (i = 0; i < args_len; i++) {
                    if (args[i] == ',') args[i] = ' ';
                }
            }

            spec = colon + 1;
            break;
        }
    }

    if (spec[0] == '\0' || strlen(spec) >= source_sz) return 0;
    strcpy(source, spec);
    return 1;
}

int osr_pick_release_asset(const char *json, const char *pattern, char *out,
                           unsigned long out_sz) {
    static const char key[] = "\"browser_download_url\"";
    const char *p = json;

    out[0] = '\0';

    for (;;) {
        const char *start;
        const char *end;
        unsigned long len;

        p = strstr(p, key);
        if (p == NULL) return 0;
        p += sizeof(key) - 1;

        while (*p == ' ' || *p == '\t' || *p == ':') p++;
        if (*p != '"') continue;

        start = p + 1;
        end = strchr(start, '"');
        if (end == NULL) return 0;

        len = (unsigned long)(end - start);
        if (len < out_sz) {
            memcpy(out, start, len);
            out[len] = '\0';
            if (osr_glob_match(pattern, osr_basename(out))) return 1;
            out[0] = '\0';
        }

        p = end + 1;
    }
}

#ifndef _WIN32

/* ===========================================================================
 * 2. the POSIX builders
 * ======================================================================== */

/* --- small local plumbing --------------------------------------------- */

/* make_tmp_dir -- `mktemp -d`: a new private directory under $TMPDIR, its
 * path into out; 0 when it cannot be made. The caller removes it. */
static int make_tmp_dir(Str *out) {
    Str tpl;
    str_init(&tpl);
    str_addzz(&tpl, osr_tmpdir(), "/tmp.XXXXXX", (const char *)NULL);
    if (mkdtemp(tpl.p) == NULL) {
        str_free(&tpl);
        return 0;
    }
    str_reset(out);
    str_addz(out, tpl.p);
    str_free(&tpl);
    return 1;
}

/* rm_rf -- `rm -rf <path>`, run rather than walked: cleanup must not be the
 * thing that fails, and rm already knows every corner case. */
static void rm_rf(const char *path) {
    char *argv[4];
    argv[0] = (char *)"rm";
    argv[1] = (char *)"-rf";
    argv[2] = (char *)path;
    argv[3] = NULL;
    (void)osr_run_quiet(argv);
}

/* find_walk -- `find <dir> -type f ... | head -n 1`, in process. name
 * matches a basename, suffix matches the tail of the whole path, and depth is
 * find's -maxdepth counted from dir. Exactly one of name/suffix is given.
 * Returns 0 when nothing below dir matches. */
static int find_walk(Str *out, const char *dir, const char *name,
                     const char *suffix, int depth) {
    DIR *d;
    struct dirent *e;
    int found = 0;

    if (depth <= 0) return 0;
    d = opendir(dir);
    if (!d) return 0;
    while (!found && (e = readdir(d)) != NULL) {
        Str path;
        struct stat st;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        str_init(&path);
        str_addzz(&path, dir, "/", e->d_name, (const char *)NULL);
        if (lstat(path.p, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                found = find_walk(out, path.p, name, suffix, depth - 1);
            } else if (S_ISREG(st.st_mode)
                       && (name != NULL ? strcmp(e->d_name, name) == 0
                                        : ends_with(str_text(&path), suffix))) {
                str_reset(out);
                str_addz(out, path.p);
                found = 1;
            }
        }
        str_free(&path);
    }
    closedir(d);
    return found;
}

/* find_file -- `find <dir> -type f -name <name> | head -n 1`. */
static int find_file(Str *out, const char *dir, const char *name) {
    return find_walk(out, dir, name, NULL, 64);
}

/* find_file_depth -- the same with find's -maxdepth. */
static int find_file_depth(Str *out, const char *dir, const char *name,
                           int depth) {
    return find_walk(out, dir, name, NULL, depth);
}

/* find_path -- `find <dir> -type f -path '*<suffix>' | head -n 1`. */
static int find_path(Str *out, const char *dir, const char *suffix) {
    return find_walk(out, dir, NULL, suffix, 64);
}

/* first_subdir -- `find <dir> -mindepth 1 -maxdepth 1 -type d | head -n 1`:
 * the single versioned directory a vendor tarball unpacks into. Sorted, so
 * an archive with two directories picks the same one on every machine. */
static int first_subdir(Str *out, const char *dir) {
    Str names;
    size_t pos = 0;
    Line line;
    int found = 0;

    str_init(&names);
    osr_list_dir(&names, dir, NULL, NULL);
    while (!found && next_line(str_text(&names), names.len, &pos, &line)) {
        Str path;
        struct stat st;

        str_init(&path);
        str_addzz(&path, dir, "/", (const char *)NULL);
        str_add(&path, line.start, line.len);
        if (lstat(path.p, &st) == 0 && S_ISDIR(st.st_mode)) {
            str_reset(out);
            str_addz(out, path.p);
            found = 1;
        }
        str_free(&path);
    }
    str_free(&names);
    return found;
}

/* make_tmp_file -- `mktemp`: a new empty file under $TMPDIR, its path into
 * out; 0 when it cannot be made. The caller unlinks it. */
static int make_tmp_file(Str *out) {
    Str tpl;
    int fd;

    str_init(&tpl);
    str_addzz(&tpl, osr_tmpdir(), "/tmp.XXXXXX", (const char *)NULL);
    fd = mkstemp(tpl.p);
    if (fd < 0) {
        str_free(&tpl);
        return 0;
    }
    close(fd);
    str_reset(out);
    str_addz(out, tpl.p);
    str_free(&tpl);
    return 1;
}

/* refresh_desktop_db -- `update-desktop-database <dir>` as root when the tool
 * exists: the best-effort tail of every builder that writes a .desktop
 * entry. */
static void refresh_desktop_db(const char *dir) {
    char *argv[3];
    if (!osr_have_cmd("update-desktop-database")) return;
    argv[0] = (char *)"update-desktop-database";
    argv[1] = (char *)dir;
    argv[2] = NULL;
    (void)osr_run_root_quiet(argv);
}

/* has_text -- `grep <needle>` over len bytes that are not NUL-terminated. */
static int has_text(const char *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    size_t i;

    if (n > len) return 0;
    for (i = 0; i + n <= len; i++) {
        if (memcmp(hay + i, needle, n) == 0) return 1;
    }
    return 0;
}

/* unpack -- extract archive into dir through lib/archive.c (the system tar
 * or unzip, else the vendored decoders); 1 on success. */
static int unpack(const char *archive, const char *dir) {
    OsrExtract o;
    osr_extract_init(&o);
    o.archive = archive;
    o.dest_dir = dir;
    return osr_extract(&o);
}

/* unpack_root -- unpack as root, dropping strip leading path components, for
 * a destination under /opt or /usr: the extraction itself is privileged
 * rather than unpacked somewhere writable and copied. */
static int unpack_root(const char *archive, const char *dir, int strip) {
    OsrExtract o;
    osr_extract_init(&o);
    o.archive = archive;
    o.dest_dir = dir;
    o.strip_components = strip;
    o.as_root = 1;
    return osr_extract(&o);
}

/* pkgconfig_env -- the `PKG_CONFIG_PATH=<value>` assignment for `env`, with
 * the system pkgconfig dirs appended. A pkg-config from Homebrew, conda or
 * nix shadows the system one and searches only its own prefix, so a source
 * build would miss system libs that are installed (wayland-client, gtk4). */
static void pkgconfig_env(Str *out) {
    const char *had = env_str("PKG_CONFIG_PATH", "");
    struct utsname u;

    str_reset(out);
    str_addz(out, "PKG_CONFIG_PATH=");
    if (*had != '\0') { str_addzz(out, had, ":", (const char *)NULL); }
    str_addz(out, "/usr/lib/");
    str_addz(out, uname(&u) == 0 ? u.machine : ""); /* `uname -m` */
    str_addz(out, "-linux-gnu/pkgconfig:/usr/lib64/pkgconfig:/usr/lib/pkgconfig"
                  ":/usr/share/pkgconfig");
}

/* build_jobs -- `${OSR_BUILD_JOBS:-$(nproc 2>/dev/null || echo 2)}`. nproc is
 * run rather than replaced with sysconf(): it honours the cpu affinity mask
 * and sysconf does not. */
static void build_jobs(Str *out) {
    const char *pinned = env_str("OSR_BUILD_JOBS", "");
    char *argv[2];
    Str raw;

    str_reset(out);
    if (*pinned != '\0') {
        str_addz(out, pinned);
        return;
    }
    str_init(&raw);
    argv[0] = (char *)"nproc";
    argv[1] = NULL;
    if (osr_run_capture(argv, &raw)) {
        str_trim_trailing(&raw, '\n');
        if (raw.len > 0) str_addz(out, str_text(&raw));
    }
    if (out->len == 0) str_addz(out, "2");
    str_free(&raw);
}

/* jobs_flag -- the same number as one `-j<n>` argument. */
static void jobs_flag(Str *out) {
    Str n;
    str_init(&n);
    build_jobs(&n);
    str_setz(out, "-j", str_text(&n), (const char *)NULL);
    str_free(&n);
}

/* Who a command runs as, which for the compiling builders is not always the
 * caller: a build runs as OSR_USER, its install as root (§8). */
typedef enum { AS_SELF, AS_ROOT, AS_USER } As;

/* run_in_dir -- `( cd <dir> && [as_root|as_user] <argv> )`, its exit status
 * (127 when it cannot start). The fork only keeps the chdir out of this
 * process. */
static int run_in_dir(const char *dir, As as, char *const argv[]) {
    pid_t pid;
    int rc;

    pid = osr_fork();
    if (pid < 0) return 127;
    if (pid == 0) {
        int rc;
        if (chdir(dir) != 0) _exit(127);
        rc = as == AS_ROOT   ? osr_run_root(argv)
             : as == AS_USER ? osr_run_user(argv)
                             : osr_run(argv);
        _exit(rc);
    }
    rc = osr_wait(pid);
    return rc < 0 ? 127 : rc;
}

/* pkg -- osr_pkg_install for a builder's own prerequisites (§1a), its result
 * ignored: the build that follows fails on what is missing. */
static void pkg(const char *const names[]) { (void)osr_pkg_install(names); }

/* read_stamp -- the version a builder stamped into path, "" when there is
 * no stamp. */
static void read_stamp(Str *out, const char *path) {
    size_t len;
    char *text = slurp(path, &len);

    str_reset(out);
    if (text == NULL) return;
    str_add(out, text, len);
    str_trim_trailing(out, '\n');
    free(text);
}

/* link_bin -- `ln -sf <target> /usr/local/bin/<name>` as root. */
static void link_bin(const char *target, const char *name) {
    Str dst;
    char *argv[5];

    str_init(&dst);
    str_setz(&dst, "/usr/local/bin/", name, (const char *)NULL);
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sf";
    argv[2] = (char *)target;
    argv[3] = dst.p;
    argv[4] = NULL;
    (void)osr_run_root(argv);
    str_free(&dst);
}

/* --- version probes ------------------------------------------------------
 * A builder that installs an upstream release compares the version on the box
 * with the newest release, so a rerun upgrades instead of skipping. */

/* version_full -- the first dotted version of a --version line ("2.63.0" in
 * "gh version 2.63.0 (2024-11-27)"). Only the FIRST run of digits counts, and
 * only when a dot and more digits follow it: "fzf 3 (0.74)" has none. */
static int version_full(Str *out, const char *line) {
    const char *p = line;
    const char *start;

    while (*p != '\0' && (*p < '0' || *p > '9')) p++;
    start = p;
    while (*p >= '0' && *p <= '9') p++;
    if (p == start || *p != '.' || p[1] < '0' || p[1] > '9') return 0;
    while (*p == '.' && p[1] >= '0' && p[1] <= '9') {
        p++;
        while (*p >= '0' && *p <= '9') p++;
    }
    str_reset(out);
    str_add(out, start, (size_t)(p - start));
    return 1;
}

/* tool_version -- the version on the first line `<tool> <arg>` prints, 0 when
 * there is no such tool or the line carries none. */
static int tool_version(Str *out, const char *tool, const char *arg) {
    Str raw;
    char *argv[3];
    size_t pos = 0;
    Line l;
    int ok = 0;

    str_reset(out);
    if (!osr_have_cmd(tool)) return 0;
    str_init(&raw);
    argv[0] = (char *)tool;
    argv[1] = (char *)arg;
    argv[2] = NULL;
    (void)osr_run_capture(argv, &raw);
    if (next_line(str_text(&raw), raw.len, &pos, &l)) {
        Str first;
        str_init(&first);
        str_add(&first, l.start, l.len);
        ok = version_full(out, str_text(&first));
        str_free(&first);
    }
    str_free(&raw);
    return ok;
}

/* tool_version_2 -- MAJOR.MINOR of a tool on PATH, 0 when there is no such
 * tool or its first line carries no version. */
static int tool_version_2(Str *out, const char *tool) {
    Str full;
    const char *dot;
    int ok;

    str_init(&full);
    ok = tool_version(&full, tool, "--version");
    if (ok) {
        dot = strchr(strchr(str_text(&full), '.') + 1, '.');
        str_reset(out);
        str_add(out, str_text(&full),
                dot != NULL ? (size_t)(dot - str_text(&full)) : full.len);
    }
    str_free(&full);
    return ok;
}

/* version_ge -- `have >= want` on MAJOR.MINOR, compared as numbers. */
static int version_ge(const char *have, const char *want) {
    long hmaj = atol(have), wmaj = atol(want);
    const char *hd = strchr(have, '.'), *wd = strchr(want, '.');
    long hmin = hd != NULL ? atol(hd + 1) : 0;
    long wmin = wd != NULL ? atol(wd + 1) : 0;

    if (hmaj != wmaj) return hmaj > wmaj;
    return hmin >= wmin;
}

/* tool_at_least -- is `<tool> --version` at least MAJOR.MINOR want? */
static int tool_at_least(const char *tool, const char *want) {
    Str have;
    int ok;
    str_init(&have);
    ok = tool_version_2(&have, tool) && version_ge(str_text(&have), want);
    str_free(&have);
    return ok;
}

/* tag_newer -- `sort -V | tail -n 1` over two vN.N.N tags: is a the later
 * release? Dotted numeric compare, leading v ignored. */
static int tag_newer(const char *a, const char *b) {
    const char *p = a, *q = b;

    if (*p == 'v') p++;
    if (*q == 'v') q++;
    for (;;) {
        long x = atol(p), y = atol(q);
        if (x != y) return x > y;
        p = strchr(p, '.');
        q = strchr(q, '.');
        if (p == NULL) return 0; /* equal, or a is shorter */
        if (q == NULL) return 1;
        p++;
        q++;
    }
}

/* version_plan -- say what replacing have ("" when nothing is installed) with
 * want means: 0 after "<name> <want> is already installed", 1 after
 * "installing <name> <want>" or "upgrading <name> <have> -> <want>". */
static int version_plan(const char *name, const char *have, const char *want) {
    if (strcmp(have, want) == 0) {
        osr_infof("%s %s is already installed - skipping the download", name,
                  want);
        return 0;
    }
    if (*have == '\0') {
        osr_infof("installing %s %s", name, want);
    } else if (tag_newer(want, have)) {
        osr_infof("upgrading %s %s -> %s", name, have, want);
    } else {
        /* A distro or a dev build ahead of the release: never downgrade. */
        osr_infof("%s %s is newer than the release %s - keeping it", name, have,
                  want);
        return 0;
    }
    return 1;
}

/* release_plan -- version_plan for the version `<tool> <arg>` reports. */
static int release_plan(const char *name, const char *tool, const char *arg,
                        const char *want) {
    Str have;
    int todo;

    str_init(&have);
    (void)tool_version(&have, tool, arg);
    todo = version_plan(name, str_text(&have), want);
    str_free(&have);
    return todo;
}

/* --- the shared primitives ------------------------------------------- */

int osr_install_tarball_bin(const char *url, const char *bin) {
    Str tmp, tar_path, found, dest;
    char *argv[7];
    int ok;

    if (osr_theme_only()) return osr_theme_only_skip("osr_install_tarball_bin");

    str_initv(&tmp, &tar_path, &found, &dest, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/pkg.tar", (const char *)NULL);

    if (!osr_fetch_download(url, tar_path.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download %s", url);
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract %s", url);
    }
    if (!find_file(&found, str_text(&tmp), bin)) {
        rm_rf(str_text(&tmp));
        osr_die("%s not found in %s", bin, url);
    }
    str_addzz(&dest, "/usr/local/bin/", bin, (const char *)NULL);
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = found.p;
    argv[4] = dest.p;
    argv[5] = NULL;
    ok = osr_run_root(argv) == 0;
    rm_rf(str_text(&tmp));

    str_freev(&tmp, &tar_path, &found, &dest, (Str *)NULL);
    return ok;
}

/* install_zip_bins -- the .zip counterpart of osr_install_tarball_bin, for
 * several binaries out of one archive (NULL-terminated bins). Warns and
 * returns 0 on failure rather than dying: its caller has a fallback route. */
static int install_zip_bins(const char *url, const char *const bins[]) {
    /* Over 40 lines: download, unpack, then install each binary. */
    Str tmp, zip_path, found, dest;
    char *argv[7];
    size_t i;
    int ok = 1;

    str_initv(&tmp, &zip_path, &found, &dest, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&zip_path, str_text(&tmp), "/pkg.zip", (const char *)NULL);

    if (!osr_fetch_download(url, zip_path.p, 0)) {
        osr_warnf("failed to download %s", url);
        ok = 0;
    }
    if (ok && !unpack(zip_path.p, tmp.p)) {
        osr_warnf("failed to extract %s", url);
        ok = 0;
    }
    for (i = 0; ok && bins[i] != NULL; i++) {
        if (!find_file(&found, str_text(&tmp), bins[i])) {
            osr_warnf("%s not found in %s", bins[i], url);
            ok = 0;
            break;
        }
        str_setz(&dest, "/usr/local/bin/", bins[i], (const char *)NULL);
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0755";
        argv[3] = found.p;
        argv[4] = dest.p;
        argv[5] = NULL;
        if (osr_run_root(argv) != 0) {
            osr_warnf("failed to install %s", bins[i]);
            ok = 0;
            break;
        }
    }
    rm_rf(str_text(&tmp));

    str_freev(&tmp, &zip_path, &found, &dest, (Str *)NULL);
    return ok;
}

/* install_local_deb -- download url as $TMPDIR/<deb>, hand it to apt-get
 * (which pulls its deps) and remove it; what names the program in errors.
 * Dies on failure. */
static int install_local_deb(const char *url, const char *deb,
                             const char *what) {
    Str tmp;
    char *argv[8];
    int rc;

    str_init(&tmp);
    str_addzz(&tmp, osr_tmpdir(), "/", deb, (const char *)NULL);
    if (!osr_fetch_download(url, tmp.p, 0))
        osr_die("failed to download %s", url);

    argv[0] = (char *)"env";
    argv[1] = (char *)"DEBIAN_FRONTEND=noninteractive";
    argv[2] = (char *)"apt-get";
    argv[3] = (char *)"install";
    argv[4] = (char *)"-y";
    argv[5] = tmp.p;
    argv[6] = NULL;
    rc = osr_run_root(argv);
    (void)unlink(tmp.p);
    str_free(&tmp);
    if (rc != 0) osr_die("failed to install %s from %s", what, deb);
    return 1;
}

/* tag_of -- the newest release tag of a repo, or a hard stop: a builder with no
 * version has nothing to download. */
static void tag_of(Str *out, const char *repo) {
    if (!osr_github_latest(out, repo))
        osr_die("failed to resolve the latest release of %s", repo);
}

/* arch -- $OSR_ARCH, the uname arch osr_detect exported ("x86_64"). */
static const char *arch(void) { return env_str("OSR_ARCH", ""); }
/* arch_deb -- $OSR_ARCH_DEB, the same in dpkg's spelling ("amd64"). */
static const char *arch_deb(void) { return env_str("OSR_ARCH_DEB", ""); }

/* tag_bare -- the release tag without its leading `v`: the version as an
 * asset names it (fzf-0.74.3-...) where the tag is v0.74.3. Points into
 * tag. */
static const char *tag_bare(const Str *tag) {
    const char *t = str_text(tag);
    return t + (t[0] == 'v' ? 1 : 0);
}

/* gh_asset -- https://github.com/<repo>/releases/download/<tag>/<asset>.
 * The asset name is composed by the caller, because only the caller knows
 * whether its vendor spells the arch amd64, x86_64 or x64. */
static void gh_asset(Str *out, const char *repo, const Str *tag,
                     const char *asset) {
    str_setz(out, "https://github.com/", repo, "/releases/download/",
             str_text(tag), "/", asset, (const char *)NULL);
}

/* newest_tag -- the newest of repo's latest 100 tags that start with want
 * ("v50.", "llvmorg-23.") and carry no prerelease suffix after it, into out;
 * 0 when none does. GitHub lists the newest first, so an old major drops off
 * the page only years after its last release. */
static int newest_tag(Str *out, const char *repo, const char *want) {
    Str json, url, tag;
    size_t wlen = strlen(want);
    const char *p;

    str_initv(&json, &url, &tag, (Str *)NULL);
    str_setz(&url, "https://api.github.com/repos/", repo, "/tags?per_page=100",
             (const char *)NULL);
    (void)osr_fetch_buffer(&json, url.p);
    str_reset(out);

    /* Every `"name": "..."` in the payload, not just the first. */
    p = str_text(&json);
    while ((p = strstr(p, "\"name\"")) != NULL) {
        const char *q = p + 6;
        p = q;
        while (*q != '\0' && is_space(*q)) q++;
        if (*q != ':') continue;
        q++;
        while (*q != '\0' && is_space(*q)) q++;
        if (*q != '"') continue;
        q++;
        str_reset(&tag);
        while (*q != '\0' && *q != '"') str_addc(&tag, *q++);
        if (strncmp(str_text(&tag), want, wlen) != 0
            || strchr(str_text(&tag) + wlen, '-') != NULL)
            continue;
        if (out->len == 0
            || tag_newer(str_text(&tag) + wlen, str_text(out) + wlen))
            str_setz(out, str_text(&tag), (const char *)NULL);
    }
    str_freev(&json, &url, &tag, (Str *)NULL);
    return out->len > 0;
}

/* arch_map -- translate this machine's uname arch into what one vendor calls
 * it, from a NULL-terminated {uname, theirs, ...} table. An arch with no entry
 * ends the run HERE, named, rather than becoming a 404 later. */
static const char *arch_map(const char *const pairs[], const char *what) {
    const char *a = arch();
    size_t i;
    for (i = 0; pairs[i] != NULL; i += 2)
        if (strcmp(a, pairs[i]) == 0) return pairs[i + 1];
    osr_die("no %s release binary for arch %s", what, a);
    return NULL;
}

/* release_check -- the newest release tag of repo into tag, then
 * release_plan against `<tool> --version`. 1 when there is a release to
 * install; 0 when the installed one is current, or when the lookup failed and
 * a copy is in place (kept, with a warning). Dies with neither. */
static int release_check(Str *tag, const char *repo, const char *name,
                         const char *tool) {
    Str have;
    int known;

    str_reset(tag);
    if (osr_github_latest_quiet(tag, repo))
        return release_plan(name, tool, "--version", tag_bare(tag));
    str_init(&have);
    known = tool_version(&have, tool, "--version");
    if (known)
        osr_warnf("could not look up the latest %s release - keeping %s %s",
                  repo, name, str_text(&have));
    str_free(&have);
    if (!known) osr_die("failed to resolve the latest release of %s", repo);
    return 0;
}

/* --- the builders ---------------------------------------------------- */

/* provide_yazi_bin -- Yazi from its prebuilt release .zip, which holds both
 * `yazi` (the TUI) and `ya` (the package CLI modules/yazi.c needs), falling
 * back to `cargo install` where there is no asset for this arch or the
 * download fails. The fallback lives in the builder so the pkgmap row still
 * resolves to one method. */
static int provide_yazi_bin(void) {
    static const char *const bins[] = { "yazi", "ya", NULL };
    const char *a = arch();
    const char *target = NULL;
    Str tag, url;
    int ok = 0;

    if (strcmp(a, "x86_64") == 0)
        target = "x86_64-unknown-linux-gnu";
    else if (strcmp(a, "aarch64") == 0)
        target = "aarch64-unknown-linux-gnu";

    if (target == NULL) {
        osr_warnf("no yazi release binary for arch %s - falling back to cargo",
                  a);
    } else {
        str_initv(&tag, &url, (Str *)NULL);
        /* Quiet: an unreachable API means the cargo route, not the end. */
        if (osr_github_latest_quiet(&tag, "sxyazi/yazi")) { /* v26.5.6 */
            Str asset;
            str_init(&asset);
            str_setz(&asset, "yazi-", target, ".zip", (const char *)NULL);
            gh_asset(&url, "sxyazi/yazi", &tag, str_text(&asset));
            str_free(&asset);
            ok = !release_plan("yazi", "yazi", "--version", tag_bare(&tag))
                 || install_zip_bins(str_text(&url), bins);
        }
        str_freev(&tag, &url, (Str *)NULL);
        if (ok) return 1;
        osr_warnf(
            "yazi release binary unavailable (%s) - falling back to cargo",
            target);
    }
    /* Needs `rust` before `yazi` in the rice where a target can land here
     * (§4). osr_pkg_cargo carries its own §2 probe and message. */
    (void)osr_pkg_cargo("yazi", "yazi-fm"); /* the TUI */
    return osr_pkg_cargo("ya", "yazi-cli"); /* the `ya` plugin/package CLI */
}

/* --- chafa ---------------------------------------------------------------- */

int osr_chafa_ok(void) { return tool_at_least("chafa", OSR_CHAFA_MIN); }

/* provide_chafa -- build chafa from the upstream release tarball, for the
 * targets whose chafa is older than OSR_CHAFA_MIN (yazi runs `chafa --probe
 * off`, and an older chafa exits on the option, leaving the preview blank).
 * Upstream ships source only. Compiles only when the chafa on PATH is not the
 * newest release; /usr/local/bin precedes /usr/bin, so it wins over an old
 * package. */
static int provide_chafa(void) {
    /* Over 40 lines: fetch, configure, make and install, each failing alone. */
    static const char *const deps[] = { "build", "chafa-build-deps", NULL };
    Str tag, tmp, tar_path, src, pc, jobs;
    char *argv[6];

    str_init(&tag);
    if (!release_check(&tag, "hpjansson/chafa", "chafa", "chafa")) {
        str_free(&tag);
        return 1;
    }
    pkg(deps);

    str_initv(&tmp, &tar_path, &src, &pc, &jobs, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/chafa.tar.xz", (const char *)NULL);
    {
        Str url, asset;
        str_initv(&url, &asset, (Str *)NULL);
        str_setz(&asset, "chafa-", tag_bare(&tag), ".tar.xz",
                 (const char *)NULL);
        gh_asset(&url, "hpjansson/chafa", &tag, str_text(&asset));
        str_free(&asset);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            rm_rf(str_text(&tmp));
            osr_die("failed to download chafa %s", tag_bare(&tag));
        }
        str_free(&url);
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract chafa %s", tag_bare(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/chafa-", tag_bare(&tag),
              (const char *)NULL);

    /* The dist tarball ships a generated ./configure: no autotools needed. */
    pkgconfig_env(&pc);
    jobs_flag(&jobs);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"./configure";
    argv[3] = (char *)"--prefix=/usr/local";
    argv[4] = NULL;
    if (run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("chafa build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = jobs.p;
    argv[2] = NULL;
    if (run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("chafa build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = (char *)"-C";
    argv[2] = src.p;
    argv[3] = (char *)"install";
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("chafa install failed");
    }
    /* libchafa lands in /usr/local/lib; refresh the loader cache so the binary
     * finds it on distros that do not scan that dir by default. */
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &src, &pc, &jobs, (Str *)NULL);
    return 1;
}

/* provide_ueberzugpp -- build Uberzug++, yazi's image preview on a graphical
 * session, from the upstream release tarball for the distros that package it
 * nowhere (Debian, Ubuntu, Fedora, Void, Alpine). Upstream installs the
 * binary `ueberzug` plus a `ueberzugpp` symlink, and yazi spawns exactly
 * `ueberzugpp`, hence the check at the end. -DENABLE_OPENCV=OFF loads images
 * through the far lighter libvips; X11 and Wayland outputs are both built. */
static int provide_ueberzugpp(void) {
    /* Over 40 lines: fetch, configure, build, install, each failing alone. */
    static const char *const deps[] = { "build", "cmake",
                                        "ueberzugpp-build-deps", NULL };
    Str tag, tmp, tar_path, src, bld, pc, jobs, cml;
    char *argv[13];

    str_init(&tag);
    if (!release_check(&tag, "jstkdng/ueberzugpp", "ueberzugpp",
                       "ueberzugpp")) {
        str_free(&tag);
        return 1;
    }
    pkg(deps);

    str_initv(&tmp, &tar_path, &src, &bld, &pc, &jobs, &cml, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/ueberzugpp.tar.gz",
              (const char *)NULL);
    {
        Str url;
        str_init(&url);
        str_addz(&url,
                 "https://github.com/jstkdng/ueberzugpp/archive/refs/tags/");
        str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            rm_rf(str_text(&tmp));
            osr_die("failed to download ueberzugpp %s", str_text(&tag));
        }
        str_free(&url);
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract ueberzugpp %s", str_text(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/ueberzugpp-", tag_bare(&tag),
              (const char *)NULL);
    str_addzz(&cml, str_text(&src), "/CMakeLists.txt", (const char *)NULL);
    if (!file_exists(str_text(&cml))) {
        rm_rf(str_text(&tmp));
        osr_die(
            "no CMakeLists.txt in the ueberzugpp tarball - its layout changed");
    }
    str_addzz(&bld, str_text(&src), "/build", (const char *)NULL);

    pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"cmake";
    argv[3] = (char *)"-S";
    argv[4] = src.p;
    argv[5] = (char *)"-B";
    argv[6] = bld.p;
    argv[7] = (char *)"-DCMAKE_BUILD_TYPE=Release";
    argv[8] = (char *)"-DCMAKE_INSTALL_PREFIX=/usr/local";
    argv[9] = (char *)"-DENABLE_OPENCV=OFF";
    argv[10] = (char *)"-DENABLE_X11=ON";
    argv[11] = (char *)"-DENABLE_WAYLAND=ON";
    argv[12] = NULL;
    if (osr_run(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("ueberzugpp cmake configure failed");
    }
    build_jobs(&jobs);
    {
        Str par;
        str_init(&par);
        str_addzz(&par, "CMAKE_BUILD_PARALLEL_LEVEL=", str_text(&jobs),
                  (const char *)NULL);
        argv[0] = (char *)"env";
        argv[1] = par.p;
        argv[2] = (char *)"cmake";
        argv[3] = (char *)"--build";
        argv[4] = bld.p;
        argv[5] = NULL;
        if (osr_run(argv) != 0) {
            str_free(&par);
            rm_rf(str_text(&tmp));
            osr_die("ueberzugpp build failed");
        }
        str_free(&par);
    }
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"--install";
    argv[2] = bld.p;
    argv[3] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("ueberzugpp install failed");
    }
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &src, &bld, &pc, &jobs, &cml, (Str *)NULL);
    if (!osr_have_cmd("ueberzugpp"))
        osr_die(
            "ueberzugpp installed but not on PATH - yazi spawns it by that exact name");
    return 1;
}

/* provide_paru -- bootstrap the paru AUR helper, the one AUR package that
 * cannot come from an AUR helper: clone its PKGBUILD and makepkg it as
 * OSR_USER (makepkg refuses root). Arch only. */
static int provide_paru(void) {
    static const char *const deps[] = { "build", "git", NULL };
    Str repo;
    char *argv[7];

    pkg(deps);
    str_init(&repo);
    str_addzz(&repo, osr_tmpdir(), "/osr-paru-build", (const char *)NULL);

    (void)osr_rm_rf_user(repo.p);
    argv[0] = (char *)"git";
    argv[1] = (char *)"clone";
    argv[2] = (char *)"--depth";
    argv[3] = (char *)"1";
    argv[4] = (char *)"https://aur.archlinux.org/paru.git";
    argv[5] = repo.p;
    argv[6] = NULL;
    if (osr_run_user(argv) != 0) osr_die("failed to clone paru AUR repo");

    argv[0] = (char *)"makepkg";
    argv[1] = (char *)"-si";
    argv[2] = (char *)"--needed";
    argv[3] = (char *)"--noconfirm";
    argv[4] = NULL;
    if (run_in_dir(str_text(&repo), AS_USER, argv) != 0) {
        (void)osr_rm_rf_user(repo.p);
        osr_die("paru build failed");
    }
    (void)osr_rm_rf_user(repo.p);
    str_free(&repo);
    return 1;
}

/* --- zig -------------------------------------------------------------------
 * Zig needs its lib/ beside the binary, so the tarball is unpacked whole into
 * /usr/local/zig-<version> and symlinked. The URL is read out of index.json
 * rather than composed: the asset naming changed between releases
 * (zig-<arch>-linux on 0.15+, zig-linux-<arch> before). */

/* zig_candidates -- the tarball URLs for arch m in index.json, one per line
 * in index order (newest release first), matching
 *   grep -oE 'https://ziglang\.org/download/[0-9][0-9.]+/[^"]+\.tar\.xz'
 *   | grep -E "zig-(<m>-linux|linux-<m>)-"
 * `[^"]+` crosses neither a quote nor a newline, and the match is leftmost-
 * longest: the last `.tar.xz` in such a run ends it. */
static void zig_candidates(Str *out, const char *json, const char *m) {
    /* Over 40 lines: the grep pipeline above, spelled out by hand. */
    static const char base[] = "https://ziglang.org/download/";
    const size_t blen = sizeof(base) - 1;
    const char *p = json;
    Str new_style, old_style;

    str_init(&new_style);
    str_addzz(&new_style, "zig-", m, "-linux-", (const char *)NULL);
    str_init(&old_style);
    str_addzz(&old_style, "zig-linux-", m, "-", (const char *)NULL);
    str_reset(out);

    while ((p = strstr(p, base)) != NULL) {
        const char *q = p + blen;
        const char *run, *end, *hit, *last = NULL;

        if (*q < '0' || *q > '9') {
            p = q;
            continue;
        } /* [0-9] */
        while ((*q >= '0' && *q <= '9') || *q == '.') q++; /* [0-9.]+ */
        if (*q != '/') {
            p = q;
            continue;
        }
        run = q + 1;
        for (end = run; *end != '\0' && *end != '"' && *end != '\n'; end++);
        for (hit = run; (hit = strstr(hit, ".tar.xz")) != NULL; hit++) {
            if (hit + 7 > end) break;
            if (hit > run) last = hit; /* [^"]+ is one or more */
        }
        if (last == NULL) {
            p = run;
            continue;
        }
        if (has_text(p, (size_t)(last + 7 - p), str_text(&new_style))
            || has_text(p, (size_t)(last + 7 - p), str_text(&old_style))) {
            str_add(out, p, (size_t)(last + 7 - p));
            str_addc(out, '\n');
        }
        p = last + 7;
    }
    str_freev(&new_style, &old_style, (Str *)NULL);
}

/* zig_url_version -- the version out of the URL's last `/download/<version>/`
 * segment; 0 when there is none. */
static int zig_url_version(Str *out, const char *url) {
    static const char seg[] = "/download/";
    const char *p = url, *hit = NULL, *start, *q;

    while ((p = strstr(p, seg)) != NULL) {
        hit = p;
        p += sizeof(seg) - 1;
    }
    if (hit == NULL) return 0;
    start = hit + sizeof(seg) - 1;
    if (*start < '0' || *start > '9') return 0;
    for (q = start; (*q >= '0' && *q <= '9') || *q == '.'; q++);
    if (*q != '/') return 0;
    str_reset(out);
    str_add(out, start, (size_t)(q - start));
    return 1;
}

int osr_build_zig(const char *want) {
    /* Over 40 lines: resolve, pick, then download and unpack as root. */
    static const char *const xz[] = { "xz", NULL };
    const char *a = arch();
    const char *m;
    Str json, cands, url, ver, dir, exe;
    size_t pos = 0;
    Line line;
    int picked = 0;

    if (osr_theme_only()) return osr_theme_only_skip("provide_zig");

    if (strcmp(a, "x86_64") == 0)
        m = "x86_64";
    else if (strcmp(a, "aarch64") == 0)
        m = "aarch64";
    else {
        osr_die("no zig tarball for arch %s", a);
        return 0;
    }

    pkg(xz); /* the tarball is .tar.xz, §1a */

    str_initv(&json, &cands, &url, (Str *)NULL);
    (void)osr_fetch_buffer(&json, "https://ziglang.org/download/index.json");
    zig_candidates(&cands, str_text(&json), m);
    str_free(&json);

    /* `grep "/$want/" | head -n 1`, or plain `head -n 1` for the newest. */
    while (!picked && next_line(str_text(&cands), cands.len, &pos, &line)) {
        if (want != NULL && *want != '\0') {
            Str pat;
            int hit;
            str_init(&pat);
            str_addzz(&pat, "/", want, "/", (const char *)NULL);
            hit = has_text(line.start, line.len, str_text(&pat));
            str_free(&pat);
            if (!hit) continue;
        }
        str_add(&url, line.start, line.len);
        picked = 1;
    }
    str_free(&cands);
    if (!picked)
        osr_die("no zig tarball found (version='%s', arch=%s)",
                (want != NULL && *want != '\0') ? want : "latest", m);

    str_init(&ver);
    if (!zig_url_version(&ver, str_text(&url))) str_addz(&ver, str_text(&url));
    str_init(&dir);
    str_addzz(&dir, "/usr/local/zig-", str_text(&ver), (const char *)NULL);
    str_init(&exe);
    str_addzz(&exe, str_text(&dir), "/zig", (const char *)NULL);

    (void)release_plan("zig", "zig", "version", str_text(&ver));
    if (access(str_text(&exe), X_OK) != 0) {
        Str tmp, tar_path;

        str_initv(&tmp, &tar_path, (Str *)NULL);
        if (!make_tmp_dir(&tmp))
            osr_die("failed to create a temporary directory");
        str_addzz(&tar_path, str_text(&tmp), "/zig.tar.xz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            rm_rf(str_text(&tmp));
            osr_die("failed to download %s", str_text(&url));
        }
        (void)osr_mkdir_p_root(dir.p);
        if (!unpack_root(tar_path.p, dir.p, 1)) {
            rm_rf(str_text(&tmp));
            osr_die("failed to extract zig %s", str_text(&ver));
        }
        rm_rf(str_text(&tmp));
        str_freev(&tmp, &tar_path, (Str *)NULL);
    }
    link_bin(exe.p, "zig");

    str_freev(&url, &ver, &dir, &exe, (Str *)NULL);
    return 1;
}

/* provide_zig -- osr_build_zig for the pkgmap row: $ZIG_VERSION, or the
 * newest stable. */
static int provide_zig(void) {
    return osr_build_zig(env_str("ZIG_VERSION", ""));
}

/* --- ghostty --------------------------------------------------------------
 * A prebuilt community binary where one exists
 * (https://ghostty.org/docs/install/binary), else the Zig source build. */

/* provide_ghostty_copr -- Fedora community binary via COPR
 * (scottames/ghostty). */
static int provide_ghostty_copr(void) {
    static const char *const deps[] = { "dnf-plugins-core",
                                        NULL }; /* dnf copr */
    char *argv[6];
    int rc;

    pkg(deps);
    argv[0] = (char *)"dnf";
    argv[1] = (char *)"copr";
    argv[2] = (char *)"enable";
    argv[3] = (char *)"-y";
    argv[4] = (char *)"scottames/ghostty";
    argv[5] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"dnf";
    argv[1] = (char *)"install";
    argv[2] = (char *)"-y";
    argv[3] = (char *)"ghostty";
    argv[4] = NULL;
    rc = osr_run_root(argv);
    if (rc != 0) osr_die("ghostty COPR install failed (exit %d)", rc);
    return 1;
}

/* provide_ghostty_deb -- the Debian/Ubuntu community .deb through the
 * mkasberg/ghostty-ubuntu installer, which detects release and arch itself.
 * It needs bash and root, so this is `<fetch> | as_root bash`, not the
 * as_user pipe the script: provider uses. */
static int provide_ghostty_deb(void) {
    static const char url[] =
        "https://raw.githubusercontent.com/mkasberg/ghostty-ubuntu/HEAD/install.sh";
    static const char *const deps[] = { "bash", NULL };
    const char *backend;
    char *argv[2];
    int fds[2];
    pid_t dl;
    int rc;

    if (!osr_have_cmd("bash")) pkg(deps);
    backend = osr_fetch_ensure();
    if (*backend == '\0')
        osr_die("no downloader found (need curl, wget, or busybox)");
    if (pipe(fds) != 0) osr_die("ghostty-ubuntu install failed (exit 1)");
    dl = osr_fetch_child(backend, url, fds[1]);
    close(fds[1]);
    if (dl < 0) {
        close(fds[0]);
        osr_die("ghostty-ubuntu install failed (exit 1)");
    }
    argv[0] = (char *)"bash";
    argv[1] = NULL;
    rc = osr_run_root_in(argv, fds[0]);
    close(fds[0]);
    (void)osr_wait(dl);
    if (rc != 0) osr_die("ghostty-ubuntu install failed (exit %d)", rc);
    return 1;
}

/* provide_ghostty -- build Ghostty from source with the exact Zig version
 * its source tree pins; the fallback for targets with no native package and
 * no community binary (older Debian/Ubuntu, Alpine). A full Zig compile, so a
 * real-desktop concern (§9), not part of the container matrix. */
static int provide_ghostty(void) {
    /* Over 40 lines: fetch, read the pinned Zig, install it, then build. */
    static const char *const deps[] = { "build",          "gtk4-dev",
                                        "libadwaita-dev", "gettext",
                                        "pkg-config",     NULL };
    Str tag, tmp, tar_path, src, zigver, pc;
    const char *ver;
    char *argv[8];
    char *pinned;
    size_t len;

    str_init(&tag);
    if (!release_check(&tag, "ghostty-org/ghostty", "ghostty", "ghostty")) {
        str_free(&tag);
        return 1;
    }
    pkg(deps);
    ver = tag_bare(&tag);

    str_initv(&tmp, &tar_path, &src, &zigver, &pc, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/ghostty.tar.gz", (const char *)NULL);
    {
        Str url;
        str_init(&url);
        str_addz(&url, "https://release.files.ghostty.org/");
        str_addzz(&url, ver, "/ghostty-", ver, ".tar.gz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            rm_rf(str_text(&tmp));
            osr_die("failed to download ghostty %s", ver);
        }
        str_free(&url);
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract ghostty");
    }
    str_addzz(&src, str_text(&tmp), "/ghostty-", ver, (const char *)NULL);

    /* `tr -d '[:space:]' <.zig-version`; absent, osr_build_zig takes the
     * newest stable. */
    {
        Str vpath;
        str_init(&vpath);
        str_addzz(&vpath, str_text(&src), "/.zig-version", (const char *)NULL);
        pinned = slurp(str_text(&vpath), &len);
        str_free(&vpath);
    }
    if (pinned != NULL) {
        size_t i;
        for (i = 0; i < len; i++) {
            if (!is_space(pinned[i])) str_addc(&zigver, pinned[i]);
        }
        free(pinned);
    }
    if (!osr_build_zig(str_text(&zigver))) {
        rm_rf(str_text(&tmp));
        osr_die("failed to install the zig ghostty pins");
    }

    pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"zig";
    argv[3] = (char *)"build";
    argv[4] = (char *)"-p";
    argv[5] = (char *)"/usr";
    argv[6] = (char *)"-Doptimize=ReleaseFast";
    argv[7] = NULL;
    if (run_in_dir(str_text(&src), AS_ROOT, argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("ghostty build failed");
    }
    rm_rf(str_text(&tmp));
    str_freev(&tag, &tmp, &tar_path, &src, &zigver, &pc, (Str *)NULL);
    return 1;
}

/* provide_wezterm -- build WezTerm from source, the route upstream documents
 * and the one recipe for every distro: no AppImage or flatpak. A full Rust
 * compile, so a real-desktop concern (§9). Needs `rust` before `wezterm` in
 * the rice (§4); the build deps come from the repo's own ./get-deps, which
 * knows every distro. */
static int provide_wezterm(void) {
    /* Over 40 lines: clone, get-deps, build and install, each failing alone. */
    static const char *const deps[] = { "build", "git", NULL };
    static const char *const bins[] = { "wezterm", "wezterm-gui",
                                        "wezterm-mux-server", NULL };
    Str cargo, src, cargo_tmpl, pc, path_env, rustup, cargo_home, from, to;
    char *argv[9];
    size_t i;

    pkg(deps);
    str_init(&cargo);
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    if (!file_is_exec(cargo.p))
        osr_die("cargo not found - install 'rust' before wezterm");

    /* A failed build keeps the checkout, so a retry resumes instead of
     * compiling from scratch; only a successful install removes it. */
    str_init(&src);
    str_addzz(&src, osr_tmpdir(), "/osr-wezterm-src", (const char *)NULL);
    str_init(&cargo_tmpl);
    str_addzz(&cargo_tmpl, str_text(&src), "/Cargo.toml", (const char *)NULL);
    if (file_exists(str_text(&cargo_tmpl))) {
        osr_infof(
            "reusing the existing wezterm checkout (%s) - rebuild is incremental",
            str_text(&src));
    } else {
        (void)osr_rm_rf_user(src.p);
        /* --branch=main as upstream documents; the submodules are vendored
         * deps, not optional. */
        argv[0] = (char *)"git";
        argv[1] = (char *)"clone";
        argv[2] = (char *)"--depth=1";
        argv[3] = (char *)"--branch=main";
        argv[4] = (char *)"--recursive";
        argv[5] = (char *)"https://github.com/wezterm/wezterm.git";
        argv[6] = src.p;
        argv[7] = NULL;
        if (osr_run_user(argv) != 0) osr_die("failed to clone wezterm");
    }
    argv[0] = (char *)"git";
    argv[1] = (char *)"submodule";
    argv[2] = (char *)"update";
    argv[3] = (char *)"--init";
    argv[4] = (char *)"--recursive";
    argv[5] = NULL;
    if (run_in_dir(str_text(&src), AS_USER, argv) != 0)
        osr_die("wezterm submodule checkout failed");

    /* get-deps runs as root but ends with `rustc --version`, and the toolchain
     * is OSR_USER's (§8): sudo resets PATH, and the rustup shims would read
     * root's empty RUSTUP_HOME ("could not choose a version of rustc to
     * run"). So all three point at OSR_USER's toolchain. */
    str_initv(&path_env, &rustup, &cargo_home, (Str *)NULL);
    str_addzz(&path_env, "PATH=", osr_mod_home(),
              "/.cargo/bin:", env_str("PATH", ""), (const char *)NULL);
    str_addzz(&rustup, "RUSTUP_HOME=", osr_mod_home(), "/.rustup",
              (const char *)NULL);
    str_addzz(&cargo_home, "CARGO_HOME=", osr_mod_home(), "/.cargo",
              (const char *)NULL);
    argv[0] = (char *)"env";
    argv[1] = path_env.p;
    argv[2] = rustup.p;
    argv[3] = cargo_home.p;
    argv[4] = (char *)"./get-deps";
    argv[5] = NULL;
    if (run_in_dir(str_text(&src), AS_ROOT, argv) != 0)
        osr_die("wezterm get-deps failed");

    str_init(&pc);
    pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = cargo.p;
    argv[3] = (char *)"build";
    argv[4] = (char *)"--release";
    argv[5] = NULL;
    if (run_in_dir(str_text(&src), AS_USER, argv) != 0)
        osr_die("wezterm build failed (checkout kept at %s - rerun to resume)",
                str_text(&src));

    str_initv(&from, &to, (Str *)NULL);
    for (i = 0; bins[i] != NULL; i++) {
        str_setz(&from, str_text(&src), "/target/release/", bins[i],
                 (const char *)NULL);
        str_setz(&to, "/usr/local/bin/", bins[i], (const char *)NULL);
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0755";
        argv[3] = from.p;
        argv[4] = to.p;
        argv[5] = NULL;
        if (osr_run_root(argv) != 0) osr_die("failed to install %s", bins[i]);
    }

    /* Cosmetic: a missing desktop entry or icon only warns. */
    str_setz(&from, str_text(&src), "/assets/wezterm.desktop",
             (const char *)NULL);
    if (file_exists(str_text(&from))) {
        argv[0] = (char *)"install";
        argv[1] = (char *)"-Dm";
        argv[2] = (char *)"0644";
        argv[3] = from.p;
        argv[4] = (char *)LOCAL_APPS_DIR "/org.wezfurlong.wezterm.desktop";
        argv[5] = NULL;
        if (osr_run_root(argv) != 0)
            osr_warn("failed to install the wezterm desktop entry");
        str_setz(&from, str_text(&src), "/assets/icon/terminal.png",
                 (const char *)NULL);
        argv[3] = from.p;
        argv[4] = (char *)"/usr/local/share/icons/hicolor/128x128/apps/"
                          "org.wezfurlong.wezterm.png";
        if (osr_run_root(argv) != 0)
            osr_warn("failed to install the wezterm icon");
    }
    (void)osr_rm_rf_user(src.p);

    str_freev(&cargo, &src, &cargo_tmpl, &pc, &path_env, &rustup, &cargo_home,
              &from, &to, (Str *)NULL);
    return 1;
}

/* provide_btop_tarball -- btop from its static musl release tarball, for the
 * releases that package none (bullseye). */
static int provide_btop_tarball(void) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    Str tag, asset, url;
    const char *a = arch_map(names, "btop");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!release_check(&tag, "aristocratos/btop", "btop", "btop")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "btop-", a, "-unknown-linux-musl.tar.gz",
             (const char *)NULL);
    gh_asset(&url, "aristocratos/btop", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "btop");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

int osr_lsd_ok(void) {
    Str have;
    int ok;
    str_init(&have);
    ok = tool_version_2(&have, "lsd");
    str_free(&have);
    return ok;
}

/* provide_lsd_tarball -- lsd from its release .tar.gz, for a dpkg too old
 * for its .deb. */
static int provide_lsd_tarball(void) {
    static const char *const names[] = { "x86_64", "x86_64-unknown-linux-gnu",
                                         "aarch64", "aarch64-unknown-linux-gnu",
                                         NULL };
    Str tag, asset, url;
    const char *a = arch_map(names, "lsd");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!release_check(&tag, "lsd-rs/lsd", "lsd", "lsd")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "lsd-", str_text(&tag), "-", a, ".tar.gz",
             (const char *)NULL);
    gh_asset(&url, "lsd-rs/lsd", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "lsd");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* --- fzf ------------------------------------------------------------------ */

int osr_fzf_ok(void) { return tool_at_least("fzf", OSR_FZF_MIN); }

int osr_clang_format_ok(void) {
    return tool_at_least("clang-format", OSR_LLVM_MAJOR);
}

int osr_llvm_ok(void) {
    return tool_at_least("clang", OSR_LLVM_MAJOR) && osr_clang_format_ok();
}

/* provide_fzf -- fzf from its upstream release tarball, for the releases
 * whose fzf is older than OSR_FZF_MIN (zsh's up-arrow picker draws with
 * --gutter, and an older fzf exits on it). A static Go binary, so it also
 * suits musl; /usr/local/bin precedes /usr/bin, so it wins over an old
 * package. */
static int provide_fzf(void) {
    /* fzf's asset arch is Go's (amd64/arm64/armv7), not uname's. */
    static const char *const names[] = { "x86_64", "amd64", "aarch64", "arm64",
                                         "armv7l", "armv7", NULL };
    Str tag, asset, url;
    const char *a = arch_map(names, "fzf");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!release_check(&tag, "junegunn/fzf", "fzf", "fzf")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "fzf-", tag_bare(&tag), "-linux_", a, ".tar.gz",
             (const char *)NULL); /* fzf-0.74.3-linux_amd64 */
    gh_asset(&url, "junegunn/fzf", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "fzf");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* fastfetch_arch -- this arch as fastfetch's assets spell it (amd64, but
 * aarch64 and armv7l), NULL for one it does not name. */
static const char *fastfetch_arch(void) {
    const char *a = arch();
    if (strcmp(a, "x86_64") == 0) return "amd64";
    if (strcmp(a, "aarch64") == 0) return "aarch64";
    if (strcmp(a, "armv7l") == 0) return "armv7l";
    return NULL;
}

/* provide_fastfetch_tarball -- fastfetch from its release .tar.gz, for a
 * dpkg too old for its .deb. No armv7l tarball. */
static int provide_fastfetch_tarball(void) {
    Str tag, asset, url;
    const char *a = fastfetch_arch();
    int ok;

    if (a == NULL || strcmp(a, "armv7l") == 0)
        osr_die("no fastfetch tarball for arch %s", arch());
    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!release_check(&tag, "fastfetch-cli/fastfetch", "fastfetch",
                       "fastfetch")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "fastfetch-linux-", a, ".tar.gz", (const char *)NULL);
    gh_asset(&url, "fastfetch-cli/fastfetch", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "fastfetch");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* provide_fastfetch_deb -- fastfetch from its official .deb, on the
 * Debian/Ubuntu releases that do not package it; an arch fastfetch does not
 * name takes dpkg's spelling. */
static int provide_fastfetch_deb(void) {
    Str tag, deb, url;
    const char *a = fastfetch_arch();
    int ok;

    if (a == NULL) a = arch_deb();
    str_initv(&tag, &deb, &url, (Str *)NULL);
    if (!release_check(&tag, "fastfetch-cli/fastfetch", "fastfetch",
                       "fastfetch")) {
        str_freev(&tag, &deb, &url, (Str *)NULL);
        return 1;
    }
    str_addzz(&deb, "fastfetch-linux-", a, ".deb", (const char *)NULL);
    gh_asset(&url, "fastfetch-cli/fastfetch", &tag, str_text(&deb));
    ok = install_local_deb(str_text(&url), str_text(&deb), "fastfetch");
    str_freev(&tag, &deb, &url, (Str *)NULL);
    return ok;
}

/* provide_lsd_deb -- lsd from its official prebuilt .deb, for the Debian/Ubuntu
 * releases too old to ship it natively (jammy). glibc build, not -musl. */
static int provide_lsd_deb(void) {
    Str tag, deb, url;
    int ok;

    str_initv(&tag, &deb, &url, (Str *)NULL);
    if (!release_check(&tag, "lsd-rs/lsd", "lsd", "lsd")) {
        str_freev(&tag, &deb, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&deb, "lsd_", tag_bare(&tag), "_", arch_deb(), ".deb",
             (const char *)NULL); /* lsd_1.2.0_amd64.deb */
    gh_asset(&url, "lsd-rs/lsd", &tag, str_text(&deb));
    ok = install_local_deb(str_text(&url), str_text(&deb), "lsd");
    str_freev(&tag, &deb, &url, (Str *)NULL);
    return ok;
}

/* --- vendor repositories, scripts and copies ----------------------------- */

/* provide_proteus -- build the theme and wallpaper picker from this repo's
 * Rust crate (../proteus, beside config/) into $OSR_HOME/.local/bin. It
 * reads this repo's themes, so source is the only route. Needs `rust`
 * before `proteus` in the rice (§4). */
static int provide_proteus(void) {
    Str cargo, src, manifest, root;
    char *argv[9];
    int rc;

    str_init(&cargo);
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    if (!file_is_exec(cargo.p))
        osr_die("cargo not found for proteus - install 'rust' before proteus");

    str_init(&src);
    str_addzz(&src, osr_mod_dotfiles(), "/../proteus", (const char *)NULL);
    str_init(&manifest);
    str_addzz(&manifest, str_text(&src), "/Cargo.toml", (const char *)NULL);
    if (!file_exists(str_text(&manifest)))
        osr_die("proteus sources not found at %s", str_text(&src));

    osr_infof("building proteus from %s", str_text(&src));
    /* --locked: the Cargo.lock this repo was tested against. */
    str_init(&root);
    str_addzz(&root, osr_mod_home(), "/.local", (const char *)NULL);
    argv[0] = cargo.p;
    argv[1] = (char *)"install";
    argv[2] = (char *)"--locked";
    argv[3] = (char *)"--path";
    argv[4] = src.p;
    argv[5] = (char *)"--root";
    argv[6] = root.p;
    argv[7] = (char *)"--force";
    argv[8] = NULL;
    rc = osr_run_user(argv);
    if (rc != 0) osr_die("proteus build failed (exit %d)", rc);

    str_freev(&cargo, &src, &manifest, &root, (Str *)NULL);
    return 1;
}

/* apt_get -- `DEBIAN_FRONTEND=noninteractive apt-get <verb> -y -q [pkg]` as
 * root; its exit status. */
static int apt_get(const char *verb, const char *pkg) {
    char *argv[8];
    size_t n = 0;

    argv[n++] = (char *)"env";
    argv[n++] = (char *)"DEBIAN_FRONTEND=noninteractive";
    argv[n++] = (char *)"apt-get";
    argv[n++] = (char *)verb;
    argv[n++] = (char *)"-y";
    argv[n++] = (char *)"-q";
    if (pkg != NULL) argv[n++] = (char *)pkg;
    argv[n] = NULL;
    return osr_run_root(argv);
}

/* apt_vendor_repo -- add a vendor's apt repository and refresh the index: its
 * key from key_url as /etc/apt/keyrings/<name>.asc (.gpg for a binary key:
 * told apart by content, as vendors serve armored keys as .gpg too),
 * and /etc/apt/sources.list.d/<name>.list holding `deb [<opts>signed-by=<key>]
 * <source>` unless a list already describes uri. opts is "" or ends in a
 * space. $OSR_APT_DIR stands in for /etc/apt. Dies when the key cannot be
 * fetched.
 *
 * signed-by= scopes the key to this one repo, and apt reads an armored key by
 * its extension, so no gpg is needed. A second list for a repo, with a second
 * signed-by, is fatal to apt 3.0, hence the uri check. */
static void apt_vendor_repo(const char *name, const char *key_url,
                            const char *uri, const char *opts,
                            const char *source) {
    const char *etc = env_str("OSR_APT_DIR", "/etc/apt");
    Str tmp, key, list, line;
    char *argv[6];
    char *body;
    size_t len = 0;
    int armored;

    str_initv(&tmp, &key, &list, &line, (Str *)NULL);
    str_setz(&list, etc, "/sources.list.d/", name, ".list", (const char *)NULL);
    if (!make_tmp_file(&tmp)) osr_die("failed to create a temporary file");
    osr_infof("adding the %s apt repository", name);
    if (!osr_fetch_download(key_url, tmp.p, 0)) {
        (void)unlink(str_text(&tmp));
        osr_die("failed to download the %s signing key", name);
    }
    body = slurp(tmp.p, &len);
    armored = body != NULL && len >= 10 && memcmp(body, "-----BEGIN", 10) == 0;
    free(body);
    str_setz(&key, etc, "/keyrings/", name, armored ? ".asc" : ".gpg",
             (const char *)NULL);
    argv[0] = (char *)"install";
    argv[1] = (char *)"-Dm";
    argv[2] = (char *)"0644";
    argv[3] = tmp.p;
    argv[4] = key.p;
    argv[5] = NULL;
    (void)osr_run_root(argv);
    (void)unlink(str_text(&tmp));

    if (!osr_apt_repo_configured(uri, list.p)) {
        str_setz(&line, "deb [", opts, "signed-by=", key.p, "] ", source, "\n",
                 (const char *)NULL);
        (void)osr_write_root(list.p, str_text(&line));
    }
    if (apt_get("update", NULL) != 0)
        osr_warnf("apt-get update failed after adding the %s repository - "
                  "trying the install anyway",
                  name);
    str_freev(&tmp, &key, &list, &line, (Str *)NULL);
}

/* apt_install_from -- `apt-get install` one package from a repo just added,
 * dying on failure. */
static void apt_install_from(const char *pkg) {
    int rc = apt_get("install", pkg);
    if (rc != 0) osr_die("failed to install %s (exit %d)", pkg, rc);
}

/* provide_yandex_browser -- Yandex Browser on Debian/Ubuntu from the vendor's
 * own apt repo, the route the vendor documents. A repo and not the one-off
 * .deb: the .deb writes the same source list in its postinst anyway, so adding
 * it up front is the same end state with apt-managed updates from the first
 * run. amd64-only: the repo declares i386 but ships an empty index for it. */
static int provide_yandex_browser(void) {
    if (strcmp(arch(), "x86_64") != 0)
        osr_die("Yandex publishes no Linux %s browser build (amd64 only)",
                arch());

    apt_vendor_repo(
        "yandex-browser",
        "https://repo.yandex.ru/yandex-browser/YANDEX-BROWSER-KEY.GPG",
        "repo.yandex.ru/yandex-browser", "arch=amd64 ",
        "https://repo.yandex.ru/yandex-browser/deb stable main");
    apt_install_from("yandex-browser-stable");

    /* lib/pkg.c probes `command -v yandex-browser` (§4); the package installs
     * yandex-browser-stable. */
    link_bin("/usr/bin/yandex-browser-stable", "yandex-browser");

    /* The postinst wrote the vendor's own list for this repo with another
     * signed-by, which apt 3.0 (Debian 13+) refuses to parse, breaking every
     * later apt call: ours was only the bootstrap. */
    osr_apt_prune_bootstrap_lists();
    if (apt_get("update", NULL) != 0)
        osr_warn(
            "apt-get update failed after handing the Yandex repo to the vendor list");
    return 1;
}

/* provide_gh_apt -- the GitHub CLI from GitHub's own apt repository, for the
 * apt releases that package no gh (Debian bullseye). apt then upgrades it. */
static int provide_gh_apt(void) {
    apt_vendor_repo(
        "githubcli",
        "https://cli.github.com/packages/githubcli-archive-keyring.gpg",
        "cli.github.com/packages", "",
        "https://cli.github.com/packages stable main");
    apt_install_from("gh");
    return 1;
}

/* provide_fastfetch_ppa -- fastfetch from its maintainer's Launchpad PPA
 * (ppa:zhangsongcui3371/fastfetch, named in the upstream README), for the
 * Ubuntu releases that package none. apt then upgrades it. */
static int provide_fastfetch_ppa(void) {
    static const char ppa[] =
        "https://ppa.launchpadcontent.net/zhangsongcui3371/fastfetch/ubuntu";
    Str source;

    str_init(&source);
    str_setz(&source, ppa, " ", env_str("OSR_CODENAME", ""), " main",
             (const char *)NULL);
    apt_vendor_repo(
        "fastfetch",
        "https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search="
        "0xEB65EE19D802F3EB1A13CFE47E2E5CB4D4865F21",
        "ppa.launchpadcontent.net/zhangsongcui3371/fastfetch", "",
        str_text(&source));
    apt_install_from("fastfetch");
    str_free(&source);
    return 1;
}

/* provide_firefox_mozilla -- Firefox from Mozilla's own apt repository, for
 * Ubuntu, whose `firefox` package only installs the snap. The pin puts the
 * repo above the Ubuntu archive, so apt never brings the snap stub back. */
static int provide_firefox_mozilla(void) {
    static const char pin[] = "Package: *\n"
                              "Pin: origin packages.mozilla.org\n"
                              "Pin-Priority: 1000\n";
    Str pref;

    apt_vendor_repo("mozilla",
                    "https://packages.mozilla.org/apt/repo-signing-key.gpg",
                    "packages.mozilla.org/apt", "",
                    "https://packages.mozilla.org/apt mozilla main");
    str_init(&pref);
    str_setz(&pref, env_str("OSR_APT_DIR", "/etc/apt"), "/preferences.d",
             (const char *)NULL);
    (void)osr_mkdir_p_root(pref.p);
    str_addz(&pref, "/mozilla");
    (void)osr_write_root(pref.p, pin);
    str_free(&pref);
    apt_install_from("firefox");
    return 1;
}

/* provide_betterlockscreen -- the lock screen the i3 config calls for both
 * xss-lock and $mod+Escape, on the distros that do not package it
 * (Debian/Ubuntu). Upstream is a shell script, so the install is a copy from
 * the release tarball, plus its systemd unit where systemd runs. */
static int provide_betterlockscreen(void) {
    /* Over 40 lines: fetch, unpack, install the script, then the unit. */
    /* The runtime closure; feh is in the rice too, but a --module run is not
     * a full rice run. */
    static const char *const deps[] = { "i3lock-color", "imagemagick",
                                        "xorg-xrandr", "feh", NULL };
    Str tag, tmp, tar_path, url, src, unit;
    char *argv[6];

    pkg(deps);
    str_init(&tag);
    if (!release_check(&tag, "betterlockscreen/betterlockscreen",
                       "betterlockscreen", "betterlockscreen")) {
        str_free(&tag);
        return 1;
    }

    str_initv(&tmp, &tar_path, &url, &src, &unit, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/bls.tar.gz", (const char *)NULL);
    str_addz(
        &url,
        "https://github.com/betterlockscreen/betterlockscreen/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download betterlockscreen %s", str_text(&tag));
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract the betterlockscreen tarball");
    }
    if (!find_file_depth(&src, str_text(&tmp), "betterlockscreen", 2)) {
        rm_rf(str_text(&tmp));
        osr_die("no betterlockscreen script in %s", str_text(&tag));
    }
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = src.p;
    argv[4] = (char *)"/usr/local/bin/betterlockscreen";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("failed to install betterlockscreen");
    }

    /* The unit that locks on suspend; on runit or OpenRC the i3 config's
     * `xss-lock --transfer-sleep-lock` carries the inhibitor instead. */
    if (find_file(&unit, str_text(&tmp), "betterlockscreen@.service")
        && strcmp(osr_mod_init(), "systemd") == 0
        && dir_exists("/usr/lib/systemd/system")) {
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0644";
        argv[3] = unit.p;
        argv[4] = (char *)"/usr/lib/systemd/system/betterlockscreen@.service";
        argv[5] = NULL;
        (void)osr_run_root(argv);
    }
    rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &url, &src, &unit, (Str *)NULL);
    if (!osr_have_cmd("betterlockscreen"))
        osr_die("betterlockscreen installed but is not on PATH");
    return 1;
}

/* provide_tcc -- TinyCC from the upstream mob branch into /usr/local, for
 * the targets that package it nowhere (Fedora, Alpine before 3.22). The
 * branch, not a tag: the last release (0.9.27, 2017) does not build against
 * a current glibc, and every distro that ships tcc ships a `mob` snapshot.
 * Nothing else links libtcc, so no ldconfig run. */
static int provide_tcc(void) {
    /* Over 40 lines: fetch, configure, make and install, each failing alone. */
    static const char *const deps[] = { "build", "tcc-build-deps", NULL };
    Str tmp, tar_path, src, jobs;
    char *argv[6];

    if (osr_have_cmd("tcc")) {
        osr_info("tcc is already installed - skipping the source build");
        return 1;
    }
    pkg(deps);

    str_initv(&tmp, &tar_path, &src, &jobs, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/tcc.tar.gz", (const char *)NULL);
    if (!osr_fetch_download(
            "https://github.com/TinyCC/tinycc/archive/refs/heads/mob.tar.gz",
            tar_path.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download the tinycc sources");
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract the tinycc tarball");
    }
    str_addzz(&src, str_text(&tmp), "/tinycc-mob", (const char *)NULL);

    /* The bounds checker (`tcc -b`, debug only) reaches for glibc's
     * __ctype_b_loc and does not compile on musl: dropped everywhere. */
    jobs_flag(&jobs);
    argv[0] = (char *)"./configure";
    argv[1] = (char *)"--prefix=/usr/local";
    argv[2] = (char *)"--config-bcheck=no";
    argv[3] = NULL;
    if (run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("tcc configure failed");
    }
    argv[0] = (char *)"make";
    argv[1] = jobs.p;
    argv[2] = NULL;
    if (run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("tcc build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = (char *)"-C";
    argv[2] = src.p;
    argv[3] = (char *)"install";
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("tcc install failed");
    }
    rm_rf(str_text(&tmp));

    str_freev(&tmp, &tar_path, &src, &jobs, (Str *)NULL);
    if (!osr_have_cmd("tcc")) osr_die("tcc installed but is not on PATH");
    return 1;
}

/* provide_autotiling -- dwindle-style splits for i3, where it is PyPI-only
 * and PEP 668 forbids a system `pip install`: the release's main.py goes to
 * /usr/local/bin and imports the packaged python3-i3ipc. */
static int provide_autotiling(void) {
    /* Over 40 lines: fetch, unpack, find and install, each failing alone. */
    static const char *const deps[] = { "python3-i3ipc", NULL };
    Str tag, tmp, tar_path, url, src;
    char *argv[6];

    pkg(deps);
    str_init(&tag);
    tag_of(&tag, "nwg-piotr/autotiling"); /* v1.9.4 */
    osr_infof("installing autotiling %s", tag_bare(&tag));

    str_initv(&tmp, &tar_path, &url, &src, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/at.tar.gz", (const char *)NULL);
    str_addz(&url,
             "https://github.com/nwg-piotr/autotiling/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download autotiling %s", str_text(&tag));
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract the autotiling tarball");
    }
    if (!find_path(&src, str_text(&tmp), "/autotiling/main.py")) {
        rm_rf(str_text(&tmp));
        osr_die("no autotiling/main.py in %s", str_text(&tag));
    }
    /* main.py has its own shebang and __main__ guard: no console_script
     * wrapper is needed. */
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = src.p;
    argv[4] = (char *)"/usr/local/bin/autotiling";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("failed to install autotiling");
    }
    rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &url, &src, (Str *)NULL);
    if (!osr_have_cmd("autotiling"))
        osr_die("autotiling installed but is not on PATH");
    return 1;
}

/* --- staged /opt installs ------------------------------------------------
 * A vendor tree is staged inside the destination's parent rather than
 * $TMPDIR: the archives are up to a gigabyte and unpack to several, which a
 * tmpfs /tmp will not hold, and the swap is then a same-filesystem rename.
 * Who owns the installed tree is chosen per app: root where this builder is
 * the update path (DataGrip), the riced user where the app's own updater
 * writes into its tree (Telegram, Zen). */

/* stage_dir -- a staging directory `<parent>/.<what>-XXXXXX` made as root and
 * handed to the invoking user, so the download and unpack run unprivileged;
 * its path into out, 0 when it cannot be made. */
static int stage_dir(Str *out, const char *parent, const char *what) {
    Str tpl, who;
    char *argv[5];
    size_t n = 0;

    str_initv(&tpl, &who, (Str *)NULL);
    str_addzz(&tpl, parent, "/.", what, "-XXXXXX", (const char *)NULL);
    (void)osr_mkdir_p_root(parent);

    /* sudo is spelled here: osr_run_root_capture would fold stderr into the
     * path. */
    if (getuid() != 0) argv[n++] = (char *)"sudo";
    argv[n++] = (char *)"mktemp";
    argv[n++] = (char *)"-d";
    argv[n++] = tpl.p;
    argv[n] = NULL;
    str_reset(out);
    if (!osr_run_capture(argv, out)) str_reset(out);
    str_trim_trailing(out, '\n');
    str_free(&tpl);
    if (out->len == 0) {
        str_free(&who);
        return 0;
    }

    argv[0] = (char *)"id";
    argv[1] = (char *)"-un";
    argv[2] = NULL;
    if (!osr_run_capture(argv, &who)) str_reset(&who);
    str_trim_trailing(&who, '\n');
    argv[0] = (char *)"chown";
    argv[1] = (char *)str_text(&who);
    argv[2] = out->p;
    argv[3] = NULL;
    (void)osr_run_root(argv);
    str_free(&who);
    return 1;
}

/* rm_rf_root -- `rm -rf <path>` as root, for a staging dir under /opt whose
 * ownership went back to root, or a tree being replaced. */
static void rm_rf_root(const char *path) {
    char *argv[4];
    argv[0] = (char *)"rm";
    argv[1] = (char *)"-rf";
    argv[2] = (char *)path;
    argv[3] = NULL;
    (void)osr_run_root(argv);
}

/* opt_install_tree -- download the archive at url (size bytes, 0 when
 * unknown) beside prefix, unpack it, and move its single top directory into
 * place as prefix. That directory must hold marker; what names the staging
 * directory and the app in errors. Dies on failure; the caller sets
 * ownership. */
static void opt_install_tree(const char *prefix, const char *url, long size,
                             const char *marker, const char *what) {
    Str tmp, archive, src, probe;
    char parent[OSR_PATH_MAX];
    char *argv[4];
    int ok;

    str_initv(&tmp, &archive, &src, &probe, (Str *)NULL);
    osr_dirname(prefix, parent, sizeof(parent));
    if (!stage_dir(&tmp, parent, what))
        osr_die("failed to create a staging directory under %s", parent);
    base_of(&probe, url);
    str_setz(&archive, str_text(&tmp), "/", str_text(&probe),
             (const char *)NULL);
    if (!osr_fetch_download(url, archive.p, size)) {
        rm_rf_root(str_text(&tmp));
        osr_die("failed to download %s", url);
    }
    ok = unpack(archive.p, tmp.p);
    (void)unlink(str_text(&archive));
    if (ok) ok = first_subdir(&src, str_text(&tmp));
    if (ok) {
        str_setz(&probe, str_text(&src), "/", marker, (const char *)NULL);
        ok = file_exists(str_text(&probe));
    }
    if (!ok) {
        rm_rf_root(str_text(&tmp));
        osr_die("the %s archive has an unexpected layout (no %s)", what,
                marker);
    }

    rm_rf_root(prefix);
    argv[0] = (char *)"mv";
    argv[1] = src.p;
    argv[2] = (char *)prefix;
    argv[3] = NULL;
    ok = osr_run_root(argv) == 0;
    rm_rf_root(str_text(&tmp));
    if (!ok) osr_die("failed to install %s into %s", what, prefix);
    str_freev(&tmp, &archive, &src, &probe, (Str *)NULL);
}

/* --- LLVM (apt.llvm.org, else the upstream release) ----------------------
 * Many releases ship an LLVM older than OSR_LLVM_MAJOR. apt.llvm.org comes
 * first, so apt keeps it current; else LLVM's own release tarball, a glibc
 * build for x86_64 and aarch64, in osr_llvm_prefix(). Either way the plain
 * names are linked into /usr/local/bin, which precedes the distro's /usr/bin.
 */
#define LLVM_REPO     "llvm/llvm-project"
#define LLVM_TAG_STEM "llvmorg-"

/* The tools put on PATH; apt.llvm.org ships each as /usr/bin/<tool>-<N>. */
static const char *const llvm_tools[] = {
    "clang", "clang++", "clang-format", "clang-tidy", "clangd", "ld.lld", NULL
};
/* The apt.llvm.org packages (each <name>-<N>) that carry llvm_tools. */
static const char *const llvm_debs[] = { "clang",  "clang-format", "clang-tidy",
                                         "clangd", "lld",          NULL };

const char *osr_llvm_prefix(void) {
    return env_str("OSR_LLVM_PREFIX", "/opt/llvm-" OSR_LLVM_MAJOR);
}

int osr_llvm_release_installed(void) {
    char stamp[OSR_PATH_MAX];
    return osr_path_join(stamp, sizeof(stamp), osr_llvm_prefix(),
                         ".osr-version")
           && file_exists(stamp);
}

/* llvm_apt_repo -- add apt.llvm.org's llvm-toolchain-<codename>-<N>; 0 when
 * this is no apt system, or apt.llvm.org carries no such suite for this
 * release or cannot be reached. */
static int llvm_apt_repo(void) {
    const char *codename = env_str("OSR_CODENAME", "");
    Str base, suite, probe, source;
    int ok;

    if (strcmp(osr_mod_pkg(), "apt") != 0 || *codename == '\0') return 0;
    str_initv(&base, &suite, &probe, &source, (Str *)NULL);
    str_setz(&base, "https://apt.llvm.org/", codename, "/", (const char *)NULL);
    str_setz(&suite, "llvm-toolchain-", codename, "-", OSR_LLVM_MAJOR,
             (const char *)NULL);
    str_setz(&probe, base.p, "dists/", suite.p, "/Release", (const char *)NULL);
    ok = osr_fetch_buffer(&source, probe.p);
    if (ok) {
        str_setz(&source, base.p, " ", suite.p, " main", (const char *)NULL);
        str_setz(&probe, "apt.llvm.org/", codename, (const char *)NULL);
        apt_vendor_repo("apt.llvm.org",
                        "https://apt.llvm.org/llvm-snapshot.gpg.key", probe.p,
                        "", str_text(&source));
    }
    str_freev(&base, &suite, &probe, &source, (Str *)NULL);
    return ok;
}

/* llvm_apt_install -- debs from apt.llvm.org, each as <name>-<N>. Dies on a
 * failed install. */
static void llvm_apt_install(const char *const debs[]) {
    Str name;
    size_t i;

    str_init(&name);
    for (i = 0; debs[i] != NULL; i++) {
        str_setz(&name, debs[i], "-", OSR_LLVM_MAJOR, (const char *)NULL);
        apt_install_from(name.p);
    }
    str_free(&name);
}

/* llvm_link -- each of tools, found as <dir>/<tool><suffix>, linked onto PATH
 * under its plain name. */
static void llvm_link(const char *dir, const char *suffix,
                      const char *const tools[]) {
    Str exe;
    size_t i;

    str_init(&exe);
    for (i = 0; tools[i] != NULL; i++) {
        str_setz(&exe, dir, "/", tools[i], suffix, (const char *)NULL);
        link_bin(exe.p, tools[i]);
    }
    str_free(&exe);
}

/* provide_clang_format -- clang-format OSR_LLVM_MAJOR from apt.llvm.org, for
 * an apt release whose clang-format is older. Only warns when apt.llvm.org
 * carries no suite for this release, or cannot be reached: the older
 * clang-format still works. */
static int provide_clang_format(void) {
    static const char *const one[] = { "clang-format", NULL };

    if (!llvm_apt_repo()) {
        osr_warnf("found no llvm-toolchain-%s-%s on apt.llvm.org - "
                  "clang-format %s is not available for this release",
                  env_str("OSR_CODENAME", ""), OSR_LLVM_MAJOR, OSR_LLVM_MAJOR);
        return 1;
    }
    osr_infof("installing clang-format %s from apt.llvm.org", OSR_LLVM_MAJOR);
    llvm_apt_install(one);
    llvm_link("/usr/bin", "-" OSR_LLVM_MAJOR, one);
    return 1;
}

/* llvm_has_glibc -- is the glibc loader LLVM's release binaries ask for
 * here? Asked of glibc rather than of musl: a glibc box may carry musl's
 * loader too. */
static int llvm_has_glibc(void) {
    return file_exists(strcmp(arch(), "aarch64") == 0
                           ? "/lib/ld-linux-aarch64.so.1"
                           : "/lib64/ld-linux-x86-64.so.2");
}

/* llvm_release -- LLVM's newest OSR_LLVM_MAJOR.x release into the prefix,
 * stamped with its version so a rerun upgrades within the major. The tree is
 * root's: a compiler a root build runs must not be writable by the user. */
static void llvm_release(const char *prefix) {
    static const char *const arches[] = { "x86_64", "X64", "aarch64", "ARM64",
                                          NULL };
    Str tag, url, stamp, have, file;
    const char *ver;

    if (!llvm_has_glibc())
        osr_die("LLVM publishes glibc builds only, and this release ships no "
                "LLVM %s",
                OSR_LLVM_MAJOR);
    str_initv(&tag, &url, &stamp, &have, &file, (Str *)NULL);
    str_setz(&stamp, prefix, "/.osr-version", (const char *)NULL);
    str_setz(&file, prefix, "/bin/clang", (const char *)NULL);
    if (access(str_text(&file), X_OK) == 0) read_stamp(&have, stamp.p);
    if (!newest_tag(&tag, LLVM_REPO, LLVM_TAG_STEM OSR_LLVM_MAJOR ".")) {
        if (have.len == 0)
            osr_die("failed to resolve the latest LLVM %s release",
                    OSR_LLVM_MAJOR);
        osr_warnf("could not look up the latest LLVM %s release - keeping %s",
                  OSR_LLVM_MAJOR, str_text(&have));
        str_setz(&tag, LLVM_TAG_STEM, str_text(&have), (const char *)NULL);
    }
    ver = str_text(&tag) + strlen(LLVM_TAG_STEM);

    if (version_plan("LLVM", str_text(&have), ver)) {
        str_setz(&file, "LLVM-", ver, "-Linux-", arch_map(arches, "LLVM"),
                 ".tar.zst", (const char *)NULL);
        gh_asset(&url, LLVM_REPO, &tag, str_text(&file));
        opt_install_tree(prefix, str_text(&url), 0, "bin/clang", "llvm");
        str_setz(&have, ver, "\n", (const char *)NULL);
        (void)osr_write_root(stamp.p, str_text(&have));
        (void)osr_chown_r("root:root", prefix);
    }
    str_freev(&tag, &url, &stamp, &have, &file, (Str *)NULL);
}

/* llvm_provide -- what (for the log) at OSR_LLVM_MAJOR: debs from apt.llvm.org
 * where it carries this release, else LLVM's own release; then tools linked
 * onto PATH. */
static int llvm_provide(const char *what, const char *const debs[],
                        const char *const tools[]) {
    char bin[OSR_PATH_MAX];

    if (llvm_apt_repo()) {
        osr_infof("installing %s %s from apt.llvm.org", what, OSR_LLVM_MAJOR);
        llvm_apt_install(debs);
        llvm_link("/usr/bin", "-" OSR_LLVM_MAJOR, tools);
        return 1;
    }
    llvm_release(osr_llvm_prefix());
    if (!osr_path_join(bin, sizeof(bin), osr_llvm_prefix(), "bin"))
        osr_die("the LLVM prefix is too long: %s", osr_llvm_prefix());
    llvm_link(bin, "", tools);
    return 1;
}

/* provide_llvm -- clang, clang-format and their tools at OSR_LLVM_MAJOR. */
static int provide_llvm(void) {
    return llvm_provide("LLVM", llvm_debs, llvm_tools);
}

/* provide_clang_format_23 -- clang-format alone at OSR_LLVM_MAJOR: from
 * apt.llvm.org it is one package; LLVM's own release ships the whole tree. */
static int provide_clang_format_23(void) {
    static const char *const one[] = { "clang-format", NULL };
    return llvm_provide("clang-format", one, one);
}

/* --- Thunderbird (Mozilla release tarball) -------------------------------- */

const char *osr_thunderbird_prefix(void) {
    return env_str("OSR_THUNDERBIRD_PREFIX", "/opt/thunderbird");
}

/* ini_version -- the Version= of a Mozilla tree's application.ini (Firefox,
 * Thunderbird, Zen), 0 when the tree has none. */
static int ini_version(Str *out, const char *dir) {
    Str path;
    char *ini;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    str_init(&path);
    str_setz(&path, dir, "/application.ini", (const char *)NULL);
    ini = slurp(str_text(&path), &len);
    str_free(&path);
    if (ini == NULL) return 0;
    while (!found && next_line(ini, len, &pos, &line)) {
        if (line.len > 8 && memcmp(line.start, "Version=", 8) == 0) {
            str_reset(out);
            str_add(out, line.start + 8, line.len - 8);
            found = 1;
        }
    }
    free(ini);
    return found;
}

/* thunderbird_version_at -- the version of the Thunderbird tree in dir, 0 when
 * there is no runnable one. */
static int thunderbird_version_at(Str *out, const char *dir) {
    Str exe;
    int ok;

    str_init(&exe);
    str_setz(&exe, dir, "/thunderbird", (const char *)NULL);
    ok = access(str_text(&exe), X_OK) == 0 && ini_version(out, dir);
    str_free(&exe);
    return ok;
}

/* thunderbird_has_version -- is the tree in dir that exact release? */
static int thunderbird_has_version(const char *dir, const Str *version) {
    Str have;
    int same;

    str_init(&have);
    same = thunderbird_version_at(&have, dir)
           && strcmp(str_text(&have), str_text(version)) == 0;
    str_free(&have);
    return same;
}

/* thunderbird_launchers -- /usr/local/bin/thunderbird and a menu entry, both
 * pointing into the prefix. 0 when either cannot be written. */
static int thunderbird_launchers(void) {
    const char *prefix = osr_thunderbird_prefix();
    Str binary, entry;
    char *argv[5];
    int ok;

    str_initv(&binary, &entry, (Str *)NULL);
    str_setz(&binary, prefix, "/thunderbird", (const char *)NULL);
    str_setz(
        &entry,
        "[Desktop Entry]\nName=Thunderbird\nComment=Send and receive mail\nExec=",
        binary.p, " %u\nIcon=", prefix,
        "/chrome/icons/default/default128.png\n"
        "Terminal=false\nType=Application\nCategories=Network;Email;\n"
        "MimeType=x-scheme-handler/mailto;message/rfc822;\n"
        "StartupNotify=true\nStartupWMClass=thunderbird\n",
        (const char *)NULL);

    argv[0] = (char *)"mkdir";
    argv[1] = (char *)"-p";
    argv[2] = (char *)"/usr/local/bin";
    argv[3] = (char *)LOCAL_APPS_DIR;
    argv[4] = NULL;
    ok = osr_run_root(argv) == 0;
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sfnT";
    argv[2] = binary.p;
    argv[3] = (char *)"/usr/local/bin/thunderbird";
    ok = ok && osr_run_root(argv) == 0
         && osr_write_root(LOCAL_APPS_DIR "/thunderbird.desktop",
                           str_text(&entry));
    if (ok) refresh_desktop_db(LOCAL_APPS_DIR);
    str_freev(&binary, &entry, (Str *)NULL);
    return ok;
}

/* thunderbird_publish -- swap the staged tree src in as prefix, as root
 * under a lock on parent; 1 on success. The lock serializes replacements and
 * the .osr-old backup lets a retry recover a swap interrupted between the
 * renames. */
static int thunderbird_publish(const char *parent, const char *src,
                               const char *prefix) {
    static const char publish[] =
        "set -e\n"
        "old=$2.osr-old\n"
        "if [ -e \"$old\" ] || [ -L \"$old\" ]; then\n"
        "    if [ ! -e \"$2\" ] && [ ! -L \"$2\" ]; then mv -T -- \"$old\" \"$2\"; fi\n"
        "fi\n"
        "chown -hR 0:0 -- \"$1\"\n"
        "rm -rf -- \"$old\"\n"
        "if [ -e \"$2\" ] || [ -L \"$2\" ]; then mv -T -- \"$2\" \"$old\"; fi\n"
        "if ! mv -T -- \"$1\" \"$2\"; then\n"
        "    if [ -e \"$old\" ] || [ -L \"$old\" ]; then mv -T -- \"$old\" \"$2\"; fi\n"
        "    exit 1\n"
        "fi\n"
        "rm -rf -- \"$old\"";
    char *argv[9];

    argv[0] = (char *)"flock";
    argv[1] = (char *)parent;
    argv[2] = (char *)"sh";
    argv[3] = (char *)"-c";
    argv[4] = (char *)publish;
    argv[5] = (char *)"thunderbird-publish";
    argv[6] = (char *)src;
    argv[7] = (char *)prefix;
    argv[8] = NULL;
    return osr_run_root(argv) == 0;
}

/* thunderbird_replace_archive -- move the patched output over archive as
 * root, only if archive is still the file original describes: a concurrent
 * upgrade can replace omni.ja while the patch is built. 1 on success. */
static int thunderbird_replace_archive(const char *parent, const char *output,
                                       const char *archive,
                                       const struct stat *original) {
    static const char replace[] =
        "set -e\n"
        "[ \"$(stat -Lc '%d:%i' -- \"$2\")\" = \"$3\" ]\n"
        "chown 0:0 -- \"$1\"\n"
        "mv -fT -- \"$1\" \"$2\"";
    char identity[64];
    char *argv[10];

    sprintf(identity, "%lu:%lu", (unsigned long)original->st_dev,
            (unsigned long)original->st_ino);
    argv[0] = (char *)"flock";
    argv[1] = (char *)parent;
    argv[2] = (char *)"sh";
    argv[3] = (char *)"-c";
    argv[4] = (char *)replace;
    argv[5] = (char *)"thunderbird-replace-archive";
    argv[6] = (char *)output;
    argv[7] = (char *)archive;
    argv[8] = identity;
    argv[9] = NULL;
    return osr_run_root(argv) == 0;
}

/* thunderbird_patch_photos -- apply the LDAP photo patch to tree's omni.ja,
 * built in staging; parent non-NULL means tree is live and the swap is
 * locked. Only warns on failure: a release whose LDAP code changed still
 * gets its security update. The patcher writes nothing on a no-op. */
static void thunderbird_patch_photos(const char *tree, const char *staging,
                                     const char *parent) {
    Str script, archive, output;
    struct stat original;
    char *argv[5];
    int ok;

    str_initv(&script, &archive, &output, (Str *)NULL);
    str_setz(&script, osr_mod_root(), "/modules/src/thunderbird-ldap-photos.py",
             (const char *)NULL);
    str_setz(&archive, tree, "/omni.ja", (const char *)NULL);
    str_setz(&output, staging, "/omni.ja", (const char *)NULL);
    argv[0] = (char *)"python3";
    argv[1] = script.p;
    argv[2] = archive.p;
    argv[3] = output.p;
    argv[4] = NULL;
    ok = stat(archive.p, &original) == 0 && osr_have_cmd("python3")
         && osr_run(argv) == 0;
    if (ok && file_exists(output.p)) {
        ok = parent != NULL ? thunderbird_replace_archive(parent, output.p,
                                                          archive.p, &original)
                            : rename(output.p, archive.p) == 0;
        if (ok) osr_info("applied the Thunderbird LDAP photo patch");
    }
    if (!ok) osr_warn("could not apply the Thunderbird LDAP photo patch");
    str_freev(&script, &archive, &output, (Str *)NULL);
}

/* provide_thunderbird_tarball -- install or upgrade Thunderbird from
 * Mozilla's newest release tarball, compared with the tree's
 * application.ini, and patch its LDAP photo code. */
static int provide_thunderbird_tarball(void) {
    /* Over 40 lines: resolve and check the URL, then patch or install. */
    static const char latest[] =
        "https://download.mozilla.org/?product=thunderbird-latest&os=linux64&lang=en-US";
    const char *prefix = osr_thunderbird_prefix();
    Str url, file, version, have, tmp, tar_path, src;
    char parent[OSR_PATH_MAX];
    int ok = 0;

    if (strcmp(arch(), "x86_64") != 0)
        osr_die(
            "the official Thunderbird release tarball requires Linux x86_64");

    str_initv(&url, &file, &version, &have, &tmp, &tar_path, &src, (Str *)NULL);
    if (!osr_fetch_final_url(&url, latest))
        osr_die("could not resolve Mozilla's current Thunderbird release");
    base_of(&file, str_text(&url));
    if (strncmp(str_text(&url), "https://", 8) != 0 || file.len <= 12 + 7
        || strncmp(str_text(&file), "thunderbird-", 12) != 0
        || !ends_with(str_text(&file), ".tar.xz"))
        osr_die("unexpected Thunderbird download URL: %s", str_text(&url));
    str_add(&version, file.p + 12, file.len - 12 - 7);

    osr_dirname(prefix, parent, sizeof(parent));
    if (thunderbird_has_version(prefix, &version)) {
        osr_infof("Thunderbird %s is already installed - skipping the download",
                  version.p);
        if (stage_dir(&tmp, parent, "thunderbird")) {
            thunderbird_patch_photos(prefix, tmp.p, parent);
            rm_rf_root(tmp.p);
        } else {
            osr_warn("could not stage the Thunderbird LDAP photo patch");
        }
    } else {
        if (!stage_dir(&tmp, parent, "thunderbird"))
            osr_die("failed to create a Thunderbird staging directory under %s",
                    parent);
        str_setz(&tar_path, tmp.p, "/", file.p, (const char *)NULL);
        str_setz(&src, tmp.p, "/thunderbird", (const char *)NULL);
        if (thunderbird_version_at(&have, prefix))
            osr_infof("upgrading Thunderbird %s -> %s", have.p, version.p);
        else
            osr_infof("installing Thunderbird %s", version.p);
        ok = osr_fetch_download(url.p, tar_path.p, 0)
             && unpack(tar_path.p, tmp.p)
             && thunderbird_has_version(src.p, &version);
        if (ok) {
            thunderbird_patch_photos(src.p, tmp.p, NULL);
            ok = thunderbird_publish(parent, src.p, prefix);
        }
        rm_rf_root(tmp.p);
        if (!ok)
            osr_die("failed to install Thunderbird %s into %s", version.p,
                    prefix);
    }
    ok = thunderbird_launchers();
    str_freev(&url, &file, &version, &have, &tmp, &tar_path, &src, (Str *)NULL);
    if (!ok) osr_die("failed to install the Thunderbird launchers");
    return 1;
}

/* --- DataGrip (JetBrains tarball) ----------------------------------------
 * JetBrains ships DataGrip for Linux as a tarball only, a self-contained tree
 * with its own JBR, so unpacking it under /opt is the supported install.
 * OSR_DATAGRIP_PREFIX is the one tree this builder owns; any other copy
 * (Toolbox, snap, flatpak, a distro package, a hand-unpacked tree) is
 * reported and left alone (§5). */
#define DATAGRIP_PREFIX "/opt/datagrip"
#define DATAGRIP_FEED \
    "https://data.services.jetbrains.com/products/releases?code=DG&latest=true&type=release"

/* datagrip_prefix -- $OSR_DATAGRIP_PREFIX, else DATAGRIP_PREFIX: a test
 * points the install at a sandbox. */
static const char *datagrip_prefix(void) {
    return env_str("OSR_DATAGRIP_PREFIX", DATAGRIP_PREFIX);
}

/* dg_path -- <prefix><suffix>, in one shared buffer that the next call
 * overwrites. */
static const char *dg_path(const char *suffix) {
    static Str held;
    static int ready = 0;
    if (!ready) {
        str_init(&held);
        ready = 1;
    }
    str_setz(&held, datagrip_prefix(), suffix, (const char *)NULL);
    return str_text(&held);
}

/* datagrip_latest -- version, url and size (0 when the feed omits it) of
 * this arch's Linux tarball, from JetBrains' releases feed. The arch key is
 * matched with its `":{"link":"` tail, so "linux" never matches
 * "linuxARM64". Dies when the feed yields no usable tarball. */
static void datagrip_latest(Str *ver, Str *url, long *size) {
    /* Over 40 lines: pick the key, scan the feed, validate the result. */
    const char *key;
    Str feed, pat;
    const char *p;

    if (strcmp(arch(), "x86_64") == 0)
        key = "linux";
    else if (strcmp(arch(), "aarch64") == 0)
        key = "linuxARM64";
    else {
        osr_die(
            "JetBrains publishes no Linux %s DataGrip build (x86_64/aarch64 only)",
            arch());
        return;
    }

    str_init(&feed);
    if (!osr_fetch_buffer(&feed, DATAGRIP_FEED))
        osr_die("failed to query the JetBrains releases feed for DataGrip");

    str_reset(ver);
    (void)osr_json_string_field(ver, str_text(&feed), "version");

    str_init(&pat);
    str_addzz(&pat, "\"", key, "\":{\"link\":\"", (const char *)NULL);
    str_reset(url);
    *size = 0;
    p = strstr(str_text(&feed), str_text(&pat));
    if (p != NULL) {
        p += pat.len;
        while (*p != '\0' && *p != '"') str_addc(url, *p++);
        if (strncmp(p, "\",\"size\":", 9) == 0) {
            p += 9;
            *size = atol(p);
        }
    }
    str_freev(&pat, &feed, (Str *)NULL);

    if (strncmp(str_text(url), "https://", 8) != 0
        || !ends_with(str_text(url), ".tar.gz"))
        osr_die(
            "could not resolve the DataGrip %s tarball from the JetBrains feed",
            key);
    if (ver->len == 0)
        osr_die(
            "could not resolve the DataGrip version from the JetBrains feed");
}

/* datagrip_version_at -- the version of an unpacked DataGrip tree.
 * product-info.json sits at the root of every JetBrains IDE tarball. */
static int datagrip_version_at(Str *out, const char *dir) {
    Str path;
    char *text;
    size_t len;
    int ok = 0;

    str_init(&path);
    str_addzz(&path, dir, "/product-info.json", (const char *)NULL);
    text = slurp(str_text(&path), &len);
    str_free(&path);
    if (text == NULL) return 0;
    str_reset(out);
    ok = osr_json_string_field(out, text, "version") && out->len > 0;
    free(text);
    return ok;
}

/* warn_glob -- osr_warnf(fmt, path) once per directory <dir>/<prefix>*
 * other than skip (NULL: none), the prefix compared case-insensitively
 * (`[Dd]ata[Gg]rip*`). */
static void warn_glob(const char *dir, const char *prefix, const char *skip,
                      const char *fmt) {
    DIR *d = opendir(dir);
    struct dirent *e;
    size_t n = strlen(prefix);

    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        Str path;
        struct stat st;

        if (strncasecmp(e->d_name, prefix, n) != 0) continue;
        str_init(&path);
        str_addzz(&path, dir, "/", e->d_name, (const char *)NULL);
        if (stat(str_text(&path), &st) == 0 && S_ISDIR(st.st_mode)
            && (skip == NULL || strcmp(str_text(&path), skip) != 0)) {
            osr_warnf(fmt, str_text(&path));
        }
        str_free(&path);
    }
    closedir(d);
}

/* have_pkg_ui -- `command -v <tool> && <tool> <args...>` quietly: the shape
 * both "is there a snap/flatpak of this" probes use. */
static int have_pkg_ui(const char *tool, const char *a1, const char *a2) {
    char *argv[4];
    if (!osr_have_cmd(tool)) return 0;
    argv[0] = (char *)tool;
    argv[1] = (char *)a1;
    argv[2] = (char *)a2;
    argv[3] = NULL;
    return osr_run_quiet(argv) == 0;
}

/* datagrip_report_foreign -- warn about each DataGrip copy this builder does
 * not own: one earlier on PATH is the one that opens, so a silent "upgraded"
 * here would upgrade a tree nobody runs. Reported, never removed (§5). */
static void datagrip_report_foreign(void) {
    Str toolbox;

    if (have_pkg_ui("snap", "list", "datagrip"))
        osr_warn(
            "a DataGrip snap is installed - it is separate from " DATAGRIP_PREFIX
            " and is not upgraded here");
    if (have_pkg_ui("flatpak", "info", "com.jetbrains.DataGrip"))
        osr_warn(
            "the com.jetbrains.DataGrip flatpak is installed - separate from " DATAGRIP_PREFIX
            ", not upgraded here");
    if (osr_pkg_native_installed("datagrip"))
        osr_warn(
            "a native 'datagrip' package is installed - separate from " DATAGRIP_PREFIX
            ", not upgraded here");

    str_init(&toolbox);
    str_addzz(&toolbox, osr_mod_home(), "/.local/share/JetBrains/Toolbox/apps",
              (const char *)NULL);
    warn_glob(
        str_text(&toolbox), "datagrip", NULL,
        "JetBrains Toolbox has its own DataGrip at %s - Toolbox updates that one, "
        "this module updates " DATAGRIP_PREFIX);
    str_free(&toolbox);
    warn_glob("/opt", "datagrip", datagrip_prefix(),
              "an unpacked DataGrip tree at %s is not owned by this module - "
              "remove it if it is a leftover");
}

/* datagrip_desktop_entry -- the launcher symlink and a menu entry for the
 * installed tree, which ships no .desktop; the icon comes from the tree.
 * Rerun-safe, so it also repairs a lost entry. Dies with no launcher. */
static void datagrip_desktop_entry(void) {
    Str exe, icon, entry;

    str_init(&exe);
    str_addz(&exe, dg_path("/bin/datagrip"));
    if (access(str_text(&exe), X_OK) != 0) {
        str_reset(&exe);
        str_addz(&exe, dg_path("/bin/datagrip.sh"));
    }
    if (access(str_text(&exe), X_OK) != 0)
        osr_die("no DataGrip launcher under %s/bin", datagrip_prefix());

    link_bin(exe.p, "datagrip");

    str_init(&icon);
    if (file_exists(dg_path("/bin/datagrip.png")))
        str_addz(&icon, dg_path("/bin/datagrip.png"));
    else if (file_exists(dg_path("/bin/datagrip.svg")))
        str_addz(&icon, dg_path("/bin/datagrip.svg"));
    else
        osr_warn(
            "no datagrip icon in the tarball - the menu entry will use the theme fallback");

    /* StartupWMClass is what the IDE actually sets on its window; without it
     * the taskbar shows a second, unnamed entry. */
    str_init(&entry);
    str_addzz(&entry,
              "[Desktop Entry]\nName=DataGrip\nComment=Database IDE\nExec=",
              str_text(&exe),
              " %f\nIcon=", icon.len > 0 ? str_text(&icon) : "datagrip",
              (const char *)NULL);
    str_addz(&entry, "\nTerminal=false\nType=Application\n"
                     "Categories=Development;IDE;Database;\n"
                     "Keywords=sql;database;jetbrains;\n"
                     "StartupNotify=true\nStartupWMClass=jetbrains-datagrip\n");
    (void)osr_write_root("/usr/share/applications/datagrip.desktop",
                         str_text(&entry));
    refresh_desktop_db("/usr/share/applications");

    str_freev(&exe, &icon, &entry, (Str *)NULL);
}

/* provide_datagrip -- install or upgrade DataGrip from the vendor tarball,
 * comparing the tree's product-info.json with the feed (§2). The tree is
 * root-owned, so the IDE's own updater cannot patch it: this builder is the
 * update path. */
static int provide_datagrip(void) {
    Str ver, url, have, base;
    long size = 0;

    str_initv(&ver, &url, (Str *)NULL);
    datagrip_latest(&ver, &url, &size);
    datagrip_report_foreign();

    str_init(&have);
    if (datagrip_version_at(&have, datagrip_prefix())
        && strcmp(str_text(&have), str_text(&ver)) == 0) {
        osr_infof(
            "DataGrip %s is already the current release - skipping the download",
            str_text(&ver));
        datagrip_desktop_entry();
        str_freev(&ver, &url, &have, (Str *)NULL);
        return 1;
    }
    if (have.len > 0)
        osr_infof("upgrading DataGrip %s -> %s", str_text(&have),
                  str_text(&ver));
    else
        osr_infof("installing DataGrip %s", str_text(&ver));
    str_free(&have);

    str_init(&base);
    base_of(&base, str_text(&url));
    osr_infof("downloading %s (%ld MiB)", str_text(&base), size / 1048576);
    opt_install_tree(datagrip_prefix(), str_text(&url), size,
                     "product-info.json", "datagrip");
    (void)osr_chown_r("0:0", datagrip_prefix());
    datagrip_desktop_entry();
    str_freev(&ver, &url, &base, (Str *)NULL);
    return 1;
}

/* --- Telegram Desktop (vendor tarball) -----------------------------------
 * The download link redirects to the current tsetup.<version>.tar.xz, a
 * self-contained Telegram/ tree. Distro packages lag, and a messenger whose
 * protocol moves is worth taking from upstream. The tree is the riced user's
 * so Telegram's own updater works, and Telegram writes its own .desktop entry
 * on first run. */
#define TELEGRAM_PREFIX "/opt/telegram-desktop"

/* telegram_latest -- version, url and size (0 when unknown) of the current
 * release, from the redirect the download link answers with. Dies when it
 * does not resolve to a tsetup tarball. */
static void telegram_latest(Str *ver, Str *url, long *size) {
    const char *link =
        env_str("OSR_TELEGRAM_URL", "https://telegram.org/dl/desktop/linux");
    Str file;
    const char *p;

    if (strcmp(arch(), "x86_64") != 0)
        osr_die("Telegram publishes no Linux %s desktop tarball (x86_64 only)",
                arch());
    str_reset(url);
    if (!osr_fetch_final_url(url, link) || !ends_with(str_text(url), ".tar.xz")
        || strstr(str_text(url), "tsetup.") == NULL)
        osr_die("could not resolve the Telegram tarball from %s", link);

    str_init(&file);
    base_of(&file, str_text(url)); /* tsetup.5.9.0.tar.xz */
    p = str_text(&file);
    if (strncmp(p, "tsetup.", 7) == 0) p += 7;
    str_reset(ver);
    str_add(ver, p, strlen(p) - 7); /* drop ".tar.xz" */
    str_free(&file);
    *size = osr_fetch_remote_size(str_text(url));
    if (*size < 0) *size = 0;
}

/* telegram_report_foreign -- warn about each Telegram copy this builder does
 * not own: one earlier on PATH is the one that opens, and each keeps its own
 * tdata, so the wrong one looks like lost chats. Reported, never removed
 * (§5). */
static void telegram_report_foreign(void) {
    if (have_pkg_ui("snap", "list", "telegram-desktop"))
        osr_warn(
            "a telegram-desktop snap is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
    if (have_pkg_ui("flatpak", "info", "org.telegram.desktop"))
        osr_warn(
            "the org.telegram.desktop flatpak is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
    if (osr_pkg_native_installed("telegram-desktop"))
        osr_warn(
            "a native 'telegram-desktop' package is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
}

/* provide_telegram -- install or update Telegram Desktop from the vendor
 * tarball. The installed version is a stamp this builder writes, since the
 * binary has no --version; after Telegram updates itself the stamp is stale
 * and a rerun reinstalls once. */
static int provide_telegram(void) {
    const char *prefix = env_str("OSR_TELEGRAM_PREFIX", TELEGRAM_PREFIX);
    Str ver, url, stamp, binary, have;
    long size = 0;

    str_initv(&ver, &url, &stamp, &binary, &have, (Str *)NULL);
    telegram_latest(&ver, &url, &size);
    telegram_report_foreign();

    str_addzz(&stamp, prefix, "/.osr-version", (const char *)NULL);
    str_addzz(&binary, prefix, "/Telegram", (const char *)NULL);
    if (access(str_text(&binary), X_OK) == 0) read_stamp(&have, stamp.p);
    if (version_plan("Telegram Desktop", str_text(&have), str_text(&ver))) {
        opt_install_tree(prefix, str_text(&url), size, "Telegram", "telegram");
        str_addc(&ver, '\n');
        (void)osr_write_root(stamp.p, str_text(&ver));
        (void)osr_chown_r(osr_mod_user(), prefix);
    }
    link_bin(binary.p, "telegram-desktop");

    str_freev(&ver, &url, &stamp, &binary, &have, (Str *)NULL);
    return 1;
}

/* --- Zen Browser (vendor tarball) -----------------------------------------
 * Zen publishes no apt repo, only a Flathub app, an AppImage and a release
 * tarball. The tarball carries Mozilla's updater, so the tree is the riced
 * user's, as Mozilla documents a tarball install. The profile (~/.zen) is
 * never touched. */
#define ZEN_PREFIX "/opt/zen"

/* zen_launchers -- `zen-browser` on PATH and the menu entry the tarball does
 * not ship, both pointing into prefix. */
static void zen_launchers(const char *prefix) {
    Str exe, entry;

    str_initv(&exe, &entry, (Str *)NULL);
    str_setz(&exe, prefix, "/zen", (const char *)NULL);
    link_bin(exe.p, "zen-browser");
    str_setz(&entry,
             "[Desktop Entry]\nName=Zen Browser\nComment=Web browser\n"
             "Keywords=web;browser;internet;\nExec=",
             exe.p, " %u\nIcon=", prefix,
             "/browser/chrome/icons/default/default128.png\n"
             "Terminal=false\nType=Application\nStartupNotify=true\n"
             "StartupWMClass=zen\nCategories=Network;WebBrowser;\n"
             "MimeType=text/html;application/xhtml+xml;"
             "x-scheme-handler/http;x-scheme-handler/https;\n"
             "Actions=new-window;new-private-window;\n\n"
             "[Desktop Action new-window]\nName=New Window\nExec=",
             exe.p,
             " --new-window %u\n\n"
             "[Desktop Action new-private-window]\nName=New Private Window\n"
             "Exec=",
             exe.p, " --private-window %u\n", (const char *)NULL);
    (void)osr_mkdir_p_root(LOCAL_APPS_DIR);
    if (!osr_write_root(LOCAL_APPS_DIR "/zen.desktop", str_text(&entry)))
        osr_warn("failed to write the Zen Browser menu entry");
    refresh_desktop_db(LOCAL_APPS_DIR);
    str_freev(&exe, &entry, (Str *)NULL);
}

/* provide_zen_browser -- install or upgrade Zen Browser from the newest
 * release tarball, compared with the version in the tree's application.ini. A
 * failed lookup keeps an installed tree. */
static int provide_zen_browser(void) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    const char *prefix = env_str("OSR_ZEN_PREFIX", ZEN_PREFIX);
    const char *a = arch_map(names, "Zen Browser");
    Str tag, have, asset, url;

    str_initv(&tag, &have, &asset, &url, (Str *)NULL);
    (void)ini_version(&have, prefix);
    if (!osr_github_latest_quiet(&tag, "zen-browser/desktop")) {
        if (have.len == 0)
            osr_die("failed to resolve the latest Zen Browser release");
        osr_warnf("could not look up the latest Zen Browser - keeping %s",
                  str_text(&have));
    } else if (version_plan("Zen Browser", str_text(&have), str_text(&tag))) {
        str_setz(&asset, "zen.linux-", a, ".tar.xz", (const char *)NULL);
        gh_asset(&url, "zen-browser/desktop", &tag, str_text(&asset));
        opt_install_tree(prefix, str_text(&url), 0, "zen", "zen");
        (void)osr_chown_r(osr_mod_user(), prefix);
    }
    zen_launchers(prefix);

    str_freev(&tag, &have, &asset, &url, (Str *)NULL);
    return 1;
}

/* --- Yandex Browser on Void (unpacked .deb) ------------------------------
 * The vendor publishes a deb and an rpm only, and void-packages has no
 * template, so the official .deb is unpacked: a self-contained Chromium tree
 * under /opt/yandex plus the launcher and .desktop entries from ./usr.
 * lib/archive.c reads both the `ar` container and the data tarball. ./etc is
 * left behind: it holds a daily `apt-get update` cron job and a "make me your
 * default browser" autostart entry. */

/* yb_deb_url -- the current yandex-browser-stable .deb URL into out and its
 * version into ver, from the vendor repo's Packages index. Dies when the
 * index names none. */
static void yb_deb_url(Str *out, Str *ver) {
    /* Over 40 lines: fetch the index, then parse one stanza. */
    static const char base[] = "https://repo.yandex.ru/yandex-browser/deb";
    Str index;
    size_t pos = 0;
    Line l;
    int in_stanza = 0, found = 0;

    str_init(&index);
    {
        Str feed;
        str_init(&feed);
        str_addzz(&feed, base, "/dists/stable/main/binary-amd64/Packages",
                  (const char *)NULL);
        (void)osr_fetch_buffer(&index, str_text(&feed));
        str_free(&feed);
    }
    str_reset(out);
    while (!found && next_line(str_text(&index), index.len, &pos, &l)) {
        Str line;
        str_init(&line);
        str_add(&line, l.start, l.len);
        if (strcmp(str_text(&line), "Package: yandex-browser-stable") == 0) {
            in_stanza = 1;
        } else if (in_stanza && strncmp(str_text(&line), "Version:", 8) == 0) {
            const char *p = str_text(&line) + 8;
            while (is_space(*p)) p++;
            str_reset(ver);
            str_addz(ver, p);
        } else if (in_stanza && strncmp(str_text(&line), "Filename:", 9) == 0) {
            const char *p = str_text(&line) + 9;
            while (is_space(*p)) p++;
            str_addzz(out, base, "/", (const char *)NULL);
            while (*p != '\0' && !is_space(*p)) str_addc(out, *p++);
            found = 1;
        }
        str_free(&line);
    }
    str_free(&index);
    if (!found)
        osr_die(
            "could not resolve the yandex-browser-stable .deb from the vendor index");
}

/* YB_STAMP -- the release provide_yandex_browser_deb last unpacked: the tree
 * carries no version of its own. */
#define YB_STAMP "/opt/yandex/browser/.osr-version"

/* provide_yandex_browser_deb -- install or upgrade Yandex Browser from the
 * unpacked .deb, against the release YB_STAMP records. */
static int provide_yandex_browser_deb(void) {
    /* Over 40 lines: fetch, open the deb, unpack its data, then place it. */
    /* Unpacked, nothing resolves the deb's library dependencies: the map row
     * lists the same closure under one logical name. */
    static const char *const deps[] = { "yandex-browser-deps", NULL };
    Str url, ver, have, tmp, deb, data, root, browser;
    char *argv[6];

    if (strcmp(arch(), "x86_64") != 0)
        osr_die("Yandex publishes no Linux %s browser build (amd64 only)",
                arch());
    pkg(deps);

    str_initv(&url, &ver, &have, (Str *)NULL);
    yb_deb_url(&url, &ver);
    read_stamp(&have, YB_STAMP);
    if (!version_plan("Yandex Browser", str_text(&have), str_text(&ver))) {
        str_freev(&url, &ver, &have, (Str *)NULL);
        return 1;
    }
    str_initv(&tmp, &deb, &data, &root, &browser, (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&deb, str_text(&tmp), "/yb.deb", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), deb.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download %s", str_text(&url));
    }
    if (!unpack(deb.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to open the Yandex Browser .deb");
    }
    /* `find <tmp> -maxdepth 1 -name 'data.tar*'`: the compression varies. */
    {
        DIR *d = opendir(str_text(&tmp));
        struct dirent *e;
        if (d) {
            while (data.len == 0 && (e = readdir(d)) != NULL) {
                if (strncmp(e->d_name, "data.tar", 8) != 0) continue;
                str_addzz(&data, str_text(&tmp), "/", e->d_name,
                          (const char *)NULL);
            }
            closedir(d);
        }
    }
    if (data.len == 0) {
        rm_rf(str_text(&tmp));
        osr_die("no data.tar in the Yandex Browser .deb");
    }
    str_addzz(&root, str_text(&tmp), "/root", (const char *)NULL);
    (void)osr_mkdir_parents(root.p);
    if (!unpack(data.p, root.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to unpack the Yandex Browser .deb");
    }
    str_addzz(&browser, str_text(&root), "/opt/yandex/browser/yandex_browser",
              (const char *)NULL);
    if (access(str_text(&browser), X_OK) != 0) {
        rm_rf(str_text(&tmp));
        osr_die(
            "no /opt/yandex/browser/yandex_browser in the .deb - its layout changed");
    }

    (void)osr_mkdir_p_root("/opt/yandex");
    rm_rf_root("/opt/yandex/browser");
    str_setz(&browser, str_text(&root), "/opt/yandex/browser",
             (const char *)NULL);
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-a";
    argv[2] = browser.p;
    argv[3] = (char *)"/opt/yandex/";
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("failed to install Yandex Browser into /opt");
    }
    str_addc(&ver, '\n');
    (void)osr_write_root(YB_STAMP, str_text(&ver));
    str_setz(&browser, str_text(&root), "/usr/.", (const char *)NULL);
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-a";
    argv[2] = browser.p;
    argv[3] = (char *)"/usr/";
    argv[4] = NULL;
    (void)osr_run_root(argv);
    rm_rf(str_text(&tmp));

    /* dpkg's postinst restores the sandbox helper's setuid bit, which no
     * unpacker keeps, and Chromium will not start without it or user
     * namespaces. */
    (void)osr_chmod("4755", "/opt/yandex/browser/yandex_browser-sandbox", 1);
    link_bin("/opt/yandex/browser/yandex-browser", "yandex-browser");
    refresh_desktop_db("/usr/share/applications");

    str_freev(&url, &ver, &have, &tmp, &deb, &data, &root, &browser,
              (Str *)NULL);
    return 1;
}

/* --- Oracle SQL Developer (vendor zip) -----------------------------------
 * Oracle publishes one platform-neutral zip (sqldeveloper-<version>-no-jre.zip)
 * plus a noarch RPM; the zip needs no package manager and no login, so it is
 * the route everywhere. OSR_SQLDEVELOPER_PREFIX is the one tree this builder
 * owns, and its version is read back from the tree, as for DataGrip.
 *
 * The no-jre zip carries no JDK and the launcher would prompt for one on
 * stdin. modules/sqldeveloper.c installs JDK 17 and this builder pins it,
 * because the distro's default `java` is often another major. */
#define SQLDEV_PREFIX "/opt/sqldeveloper"
#define SQLDEV_PAGE \
    "https://www.oracle.com/database/sqldeveloper/technologies/download/"
#define SQLDEV_XRENDER "-Dsun.java2d.xrender=false"
#define SQLDEV_BIN     "/usr/local/bin/sqldeveloper"
#define SQLDEV_XMX     "1024M"

/* sqldev_prefix -- $OSR_SQLDEVELOPER_PREFIX, else SQLDEV_PREFIX. */
static const char *sqldev_prefix(void) {
    return env_str("OSR_SQLDEVELOPER_PREFIX", SQLDEV_PREFIX);
}

/* sd_path -- <prefix><suffix>, in one shared buffer that the next call
 * overwrites. */
static const char *sd_path(const char *suffix) {
    static Str held;
    static int ready = 0;
    if (!ready) {
        str_init(&held);
        ready = 1;
    }
    str_setz(&held, sqldev_prefix(), suffix, (const char *)NULL);
    return str_text(&held);
}

/* sqldev_latest -- the current zip's URL and version, scraped off Oracle's
 * download page: the version is the part of the linked name between
 * "sqldeveloper-" and "-no-jre.zip". Dies when the page has no such link. */
static void sqldev_latest(Str *ver, Str *url) {
    const char *tail = "-no-jre.zip";
    Str page;
    const char *text, *hit, *start, *dash;

    str_init(&page);
    if (!osr_fetch_buffer(&page, SQLDEV_PAGE))
        osr_die("failed to read the Oracle SQL Developer download page");

    text = str_text(&page);
    str_reset(url);
    for (hit = strstr(text, tail); hit != NULL; hit = strstr(hit + 1, tail)) {
        /* Back up to the delimiter of the href this name sits in. */
        for (start = hit; start > text && *start != '"' && *start != '\''
                          && *start != '>' && *start != ' ';
             start--);
        if (*start == '"' || *start == '\'' || *start == '>' || *start == ' ')
            start++;
        if (strncmp(start, "https://", 8) != 0) continue;
        if (strstr(start, "sqldeveloper-") == NULL) continue;
        str_add(url, start, (size_t)(hit - start) + strlen(tail));
        break;
    }
    str_free(&page);

    if (url->len == 0)
        osr_die(
            "could not find the sqldeveloper-<version>-no-jre.zip link on %s",
            SQLDEV_PAGE);

    dash = strstr(str_text(url), "sqldeveloper-");
    dash += strlen("sqldeveloper-");
    str_reset(ver);
    str_add(ver, dash, strlen(dash) - strlen(tail));
    if (ver->len == 0)
        osr_die("could not read the SQL Developer version out of %s",
                str_text(url));
}

/* sqldev_version_at -- VER_FULL out of the version.properties of the tree at
 * dir; 0 when it has none. */
static int sqldev_version_at(Str *out, const char *dir) {
    Str path;
    char *text;
    size_t len;
    const char *p;

    str_init(&path);
    str_addzz(&path, dir, "/sqldeveloper/bin/version.properties",
              (const char *)NULL);
    text = slurp(str_text(&path), &len);
    str_free(&path);
    if (text == NULL) return 0;

    str_reset(out);
    p = strstr(text, "VER_FULL=");
    if (p != NULL) {
        p += strlen("VER_FULL=");
        while (*p != '\0' && *p != '\n' && *p != '\r') str_addc(out, *p++);
    }
    free(text);
    return out->len > 0;
}

/* sqldev_jdk_home -- a JDK 17 home under /usr/lib/jvm
 * ($OSR_SQLDEVELOPER_JVM_DIR for a test) into out, 0 when there is none.
 * Debian, Arch, Fedora, Alpine and Void all put their JDKs there, under a
 * name carrying the major version. */
static int sqldev_jdk_home(Str *out) {
    const char *dir = env_str("OSR_SQLDEVELOPER_JVM_DIR", "/usr/lib/jvm");
    Str names;
    size_t pos = 0;
    Line line;
    int found = 0;

    str_init(&names);
    osr_list_dir(&names, dir, NULL, NULL);
    while (!found && next_line(str_text(&names), names.len, &pos, &line)) {
        Str path;
        str_init(&path);
        str_addzz(&path, dir, "/", (const char *)NULL);
        str_add(&path, line.start, line.len);
        str_addz(&path, "/bin/java");
        if (has_text(line.start, line.len, "17")
            && file_exists(str_text(&path))) {
            str_setz(out, dir, "/", (const char *)NULL);
            str_add(out, line.start, line.len);
            found = 1;
        }
        str_free(&path);
    }
    str_free(&names);
    return found;
}

/* sqldev_clear_stale_user_pin -- comment out each SetJavaHome in the
 * per-user ~/.sqldeveloper/<version>/product.conf whose JDK has no bin/java.
 * That file survives reinstalls and overrides the tree's pin, and a dead one
 * leaves the launcher prompting for a JDK with no terminal: it seems to hang.
 * A pin to a JDK that exists is left alone. */
static void sqldev_clear_stale_user_pin(void) {
    /* Over 40 lines: a loop over versions around a loop over lines. */
    Str dir, names, conf, text, java;
    size_t pos = 0;
    Line ver;

    str_init(&dir);
    str_addzz(&dir, osr_home(), "/.sqldeveloper", (const char *)NULL);
    str_init(&names);
    osr_list_dir(&names, str_text(&dir), NULL, NULL);
    str_init(&conf);
    str_init(&text);
    str_init(&java);

    while (next_line(str_text(&names), names.len, &pos, &ver)) {
        char *had;
        size_t len, at = 0;
        Line line;
        int stale = 0;

        str_setz(&conf, str_text(&dir), "/", (const char *)NULL);
        str_add(&conf, ver.start, ver.len);
        str_addz(&conf, "/product.conf");
        had = slurp(str_text(&conf), &len);
        if (had == NULL) continue;

        str_reset(&text);
        while (next_line(had, len, &at, &line)) {
            if (line.len > 12 && strncmp(line.start, "SetJavaHome ", 12) == 0) {
                str_reset(&java);
                str_add(&java, line.start + 12, line.len - 12);
                str_trim_trailing(&java, '\r');
                str_trim_trailing(&java, ' ');
                str_addz(&java, "/bin/java");
                if (!file_exists(str_text(&java))) {
                    str_addz(&text, "# ");
                    stale = 1;
                }
            }
            str_add(&text, line.start, line.len);
            str_addc(&text, '\n');
        }
        free(had);
        if (stale) {
            (void)osr_write_user(str_text(&conf), str_text(&text));
            osr_infof(
                "commented out a stale SetJavaHome in %s - it pointed at a "
                "JDK that is gone, and it overrides the system pin",
                str_text(&conf));
        }
    }
    str_freev(&dir, &names, &conf, &text, &java, (Str *)NULL);
}

/* sqldev_pin_jdk -- append the directives this install needs to the tree's
 * sqldeveloper/bin/sqldeveloper.conf, keeping Oracle's VM options. A
 * directive already present is left as it is, edited or not. The jdk.conf
 * beside it is in nobody's include chain (sqldeveloper.conf -> ide.conf ->
 * ide/bin/jdk.conf), so a directive there reaches no JVM.
 *   SetJavaHome    the JDK 17, so the launcher does not prompt for one.
 *   xrender=false  Java2D's XRender pipeline dies on XWayland with
 *                  "RenderBadPicture (invalid Picture parameter)".
 *   heap           OSR_SQLDEVELOPER_XMX instead of ide.conf's 2G, and idle
 *                  heap handed back to the OS. As Add64VMOption: the launcher
 *                  adds that bucket after every conf file, so only a later
 *                  entry in it beats ide.conf's -Xmx2G. */
static void sqldev_pin_jdk(void) {
    /* Over 40 lines: three directives, each appended only when missing. */
    const char *conf = sd_path("/sqldeveloper/bin/sqldeveloper.conf");
    Str home, text, xmx;
    char *had;
    size_t len;
    int changed = 0;

    sqldev_clear_stale_user_pin();

    str_init(&home);
    if (!sqldev_jdk_home(&home))
        osr_warn(
            "no JDK 17 found under /usr/lib/jvm - SQL Developer will search "
            "PATH and ask for a JDK on first launch if it finds none");

    had = slurp(conf, &len);
    str_init(&text);
    if (had != NULL) {
        str_add(&text, had, len);
        if (text.len > 0 && text.p[text.len - 1] != '\n') str_addc(&text, '\n');
    }
    if (home.len > 0
        && (had == NULL || !has_text(had, len, "\nSetJavaHome "))) {
        str_addzz(&text, "SetJavaHome ", str_text(&home), "\n",
                  (const char *)NULL);
        osr_infof("SQL Developer will run on %s", str_text(&home));
        changed = 1;
    }
    /* The needle carries the leading newline: the vendor file ships this
     * option as a commented-out example. */
    if (had == NULL || !has_text(had, len, "\nAddVMOption " SQLDEV_XRENDER)) {
        str_addzz(&text, "AddVMOption ", SQLDEV_XRENDER, "\n",
                  (const char *)NULL);
        changed = 1;
    }
    str_init(&xmx);
    str_addz(&xmx, env_str("OSR_SQLDEVELOPER_XMX", SQLDEV_XMX));
    if (had == NULL || !has_text(had, len, "Add64VMOption -Xmx")) {
        str_addzz(&text, "Add64VMOption -Xmx", str_text(&xmx), "\n",
                  "Add64VMOption -Xms64M\n"
                  /* The JVM refuses a MinHeapFreeRatio (40 by default) above
                   * MaxHeapFreeRatio, so both are set. */
                  "Add64VMOption -XX:MinHeapFreeRatio=10\n"
                  "Add64VMOption -XX:MaxHeapFreeRatio=30\n"
                  "Add64VMOption -XX:G1PeriodicGCInterval=300000\n",
                  (const char *)NULL);
        osr_infof("SQL Developer heap capped at %s (OSR_SQLDEVELOPER_XMX), "
                  "down from Oracle's 2G",
                  str_text(&xmx));
        changed = 1;
    }
    free(had);
    if (changed) (void)osr_write_root(conf, str_text(&text));
    str_freev(&home, &text, &xmx, (Str *)NULL);
}

/* sqldev_desktop_entry -- a wrapper on PATH and a menu entry, which the zip
 * does not ship; both run sqldeveloper/bin/sqldeveloper, since the tree's
 * sqldeveloper.sh is only correct when reached as itself. Rerun-safe, so it
 * repairs a lost entry. Dies when the tree has no launcher.
 *
 * The wrapper's path is removed before it is written: tee follows a symlink,
 * and a link left there into the tree would make the wrapper overwrite the
 * very script it execs, which then spins at 100% CPU. */
static void sqldev_desktop_entry(void) {
    Str entry, icon, exe;

    /* sd_path hands back one shared buffer, so the launcher path is copied
     * before the icon lookup overwrites it. */
    str_init(&exe);
    str_addz(&exe, sd_path("/sqldeveloper/bin/sqldeveloper"));
    if (!file_exists(str_text(&exe)))
        osr_die("no sqldeveloper/bin/sqldeveloper under %s", sqldev_prefix());
    (void)osr_chmod("755", exe.p, 1);

    str_init(&entry);
    str_addzz(&entry, "#!/bin/sh\ncd ", sd_path("/sqldeveloper/bin"),
              " || exit 1\nexec bash sqldeveloper \"$@\"\n",
              (const char *)NULL);
    rm_rf_root(SQLDEV_BIN);
    (void)osr_write_root(SQLDEV_BIN, str_text(&entry));
    (void)osr_chmod("755", (char *)SQLDEV_BIN, 1);
    str_reset(&entry);

    str_init(&icon);
    str_addz(&icon, sd_path("/icon.png"));
    str_addzz(&entry,
              "[Desktop Entry]\nName=Oracle SQL Developer\n"
              "Comment=Database IDE for Oracle Database\nExec=" SQLDEV_BIN
              "\nIcon=",
              file_exists(str_text(&icon)) ? str_text(&icon) : "sqldeveloper",
              (const char *)NULL);
    str_addz(&entry, "\nTerminal=false\nType=Application\n"
                     "Categories=Development;IDE;Database;\n"
                     "Keywords=sql;database;oracle;\n"
                     "StartupNotify=true\nStartupWMClass=sqldeveloper\n");
    (void)osr_write_root("/usr/share/applications/sqldeveloper.desktop",
                         str_text(&entry));
    refresh_desktop_db("/usr/share/applications");

    str_freev(&exe, &icon, &entry, (Str *)NULL);
}

/* provide_sqldeveloper -- install or upgrade SQL Developer from the vendor
 * zip, comparing the tree's version with the download page's (§2), then pin
 * its JDK and write its launchers. */
static int provide_sqldeveloper(void) {
    Str ver, url, have;
    long size;

    str_initv(&ver, &url, (Str *)NULL);
    sqldev_latest(&ver, &url);
    if (osr_pkg_native_installed("sqldeveloper"))
        osr_warn(
            "a native 'sqldeveloper' package is installed - separate from " SQLDEV_PREFIX
            ", not upgraded here");

    str_init(&have);
    if (sqldev_version_at(&have, sqldev_prefix())
        && strcmp(str_text(&have), str_text(&ver)) == 0) {
        osr_infof(
            "SQL Developer %s is already the current release - skipping the download",
            str_text(&ver));
        sqldev_pin_jdk();
        sqldev_desktop_entry();
        str_freev(&ver, &url, &have, (Str *)NULL);
        return 1;
    }
    if (have.len > 0)
        osr_infof("upgrading SQL Developer %s -> %s", str_text(&have),
                  str_text(&ver));
    else
        osr_infof("installing SQL Developer %s", str_text(&ver));
    str_free(&have);

    size = osr_fetch_remote_size(str_text(&url));
    if (size < 0) size = 0;
    osr_infof("downloading the SQL Developer zip (%ld MiB)", size / 1048576);
    opt_install_tree(sqldev_prefix(), str_text(&url), size, "sqldeveloper.sh",
                     "sqldeveloper");
    (void)osr_chown_r("0:0", sqldev_prefix());
    sqldev_pin_jdk();
    sqldev_desktop_entry();

    str_freev(&ver, &url, (Str *)NULL);
    return 1;
}

/* --- AmneziaVPN ----------------------------------------------------------
 * The release binary where there is one for this arch, else a full Qt/QML
 * source build, inside one builder so the pkgmap row stays one method. */

static int provide_amneziavpn_source(void);

/* provide_amneziavpn -- AmneziaVPN from the release's QtIFW installer into
 * /opt/AmneziaVPN, or the source build where there is no release for this
 * arch or it cannot be fetched. */
static int provide_amneziavpn(void) {
    /* Over 40 lines: the release route with its fallback at each step. */
    Str tag, tmp, tar_path, url, bin;
    char *argv[10];
    int rc;

    if (strcmp(arch(), "x86_64") != 0) {
        osr_warnf(
            "no AmneziaVPN release binary for arch %s - falling back to the source build",
            arch());
        return provide_amneziavpn_source();
    }
    /* Quiet: an unreachable API means the fallback, not the end. */
    str_init(&tag);
    if (osr_github_latest_quiet(
            &tag, "amnezia-vpn/amnezia-client")) { /* 4.8.21.0, no v */
        osr_infof("installing AmneziaVPN %s", str_text(&tag));
        str_initv(&tmp, &tar_path, &url, &bin, (Str *)NULL);
        if (!make_tmp_dir(&tmp))
            osr_die("failed to create a temporary directory");
        str_addzz(&tar_path, str_text(&tmp), "/amnezia.tar",
                  (const char *)NULL);
        str_setz(&bin, "AmneziaVPN_", str_text(&tag), "_linux_x64.tar",
                 (const char *)NULL);
        gh_asset(&url, "amnezia-vpn/amnezia-client", &tag, str_text(&bin));
        str_reset(&bin);
        if (osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            if (unpack(tar_path.p, tmp.p))
                (void)find_path(&bin, str_text(&tmp), ".bin");
        }
        if (bin.len > 0) {
            (void)chmod(str_text(&bin), 0755);
            argv[0] = bin.p;
            argv[1] = (char *)"install";
            argv[2] = (char *)"--root";
            argv[3] = (char *)"/opt/AmneziaVPN";
            argv[4] = (char *)"--accept-licenses";
            argv[5] = (char *)"--accept-messages";
            argv[6] = (char *)"--confirm-command";
            argv[7] = (char *)"-p";
            argv[8] = (char *)"minimal";
            argv[9] = NULL;
            rc = osr_run_root(argv);
            rm_rf(str_text(&tmp));
            /* An installer that ran and failed is a broken target that a
             * 40-minute build will not fix. */
            if (rc != 0)
                osr_die("AmneziaVPN headless install failed (exit %d)", rc);
            link_bin("/opt/AmneziaVPN/AmneziaVPN", "amneziavpn");
            str_freev(&tag, &tmp, &tar_path, &url, &bin, (Str *)NULL);
            return 1;
        }
        rm_rf(str_text(&tmp));
        str_freev(&tmp, &tar_path, &url, &bin, (Str *)NULL);
    }
    osr_warnf(
        "AmneziaVPN release binary unavailable (tag='%s') - falling back to the "
        "source build. Have God with you: a full Qt/QML compile and link, plus its "
        "conan deps, can be >24GB RSS observed. Lower OSR_BUILD_JOBS or add swap "
        "if it OOMs.",
        tag.len > 0 ? str_text(&tag) : "unresolved");
    str_free(&tag);
    return provide_amneziavpn_source();
}

/* amnezia_checkout -- the client's source in src: a fresh clone, or the
 * checkout a failed build kept, which a retry resumes. Dies on failure. */
static void amnezia_checkout(char *src) {
    Str cml;
    char *argv[8];

    str_init(&cml);
    str_addzz(&cml, src, "/CMakeLists.txt", (const char *)NULL);
    if (file_exists(str_text(&cml))) {
        osr_infof(
            "reusing the existing amnezia-client checkout (%s) - rebuild is incremental",
            src);
        /* Only the reuse path needs this; --recursive already did it on a
         * fresh clone. */
        argv[0] = (char *)"git";
        argv[1] = (char *)"submodule";
        argv[2] = (char *)"update";
        argv[3] = (char *)"--init";
        argv[4] = (char *)"--recursive";
        argv[5] = NULL;
        if (run_in_dir(src, AS_USER, argv) != 0)
            osr_die("amnezia-client submodule checkout failed");
    } else {
        (void)osr_rm_rf_user(src);
        argv[0] = (char *)"git";
        argv[1] = (char *)"clone";
        argv[2] = (char *)"--depth";
        argv[3] = (char *)"1";
        argv[4] = (char *)"--recursive";
        argv[5] = (char *)"https://github.com/amnezia-vpn/amnezia-client.git";
        argv[6] = src;
        argv[7] = NULL;
        if (osr_run_user(argv) != 0) osr_die("failed to clone amnezia-client");
    }
    str_free(&cml);
}

/* amnezia_build -- configure, compile and install the checkout in src into
 * /opt/AmneziaVPN. Dies on failure, keeping the checkout. */
static void amnezia_build(char *src) {
    /* Over 40 lines: three cmake commands, each with its own failure. */
    Str bld, jobs;
    char *argv[9];

    str_init(&bld);
    str_addzz(&bld, src, "/build", (const char *)NULL);
    /* Configure and build as OSR_USER: cmake's conan provider writes ~/.conan2
     * and pulls the prebuilt recipes, which must NOT land in root's home (§8).
     * CMAKE_PREFIX_PATH=/usr points it at the distro Qt6. */
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"-S";
    argv[2] = src;
    argv[3] = (char *)"-B";
    argv[4] = bld.p;
    argv[5] = (char *)"-DCMAKE_BUILD_TYPE=Release";
    argv[6] = (char *)"-DCMAKE_PREFIX_PATH=/usr";
    argv[7] = (char *)"-DCMAKE_INSTALL_PREFIX=/opt/AmneziaVPN";
    argv[8] = NULL;
    if (osr_run_user(argv) != 0)
        osr_die("amnezia-client cmake configure failed");

    str_init(&jobs);
    str_addzz(&jobs,
              "CMAKE_BUILD_PARALLEL_LEVEL=", env_str("OSR_BUILD_JOBS", "1"),
              (const char *)NULL);
    argv[0] = (char *)"env";
    argv[1] = jobs.p;
    argv[2] = (char *)"cmake";
    argv[3] = (char *)"--build";
    argv[4] = bld.p;
    argv[5] = NULL;
    if (osr_run_user(argv) != 0)
        osr_die(
            "amnezia-client build failed (checkout kept at %s - rerun to resume; "
            "OOM? lower OSR_BUILD_JOBS or add swap)",
            src);
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"--install";
    argv[2] = bld.p;
    argv[3] = (char *)"--component";
    argv[4] = (char *)"AmneziaVPN";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) osr_die("amnezia-client install failed");
    str_freev(&bld, &jobs, (Str *)NULL);
}

/* amnezia_place_files -- place the desktop entry, icon and both command
 * names that the install component leaves at the prefix root, as upstream's
 * deploy/data/linux/post_install.sh does. Only warns. */
static void amnezia_place_files(void) {
    char *argv[6];

    argv[0] = (char *)"install";
    argv[1] = (char *)"-Dm";
    argv[2] = (char *)"0644";
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.desktop";
    argv[4] = (char *)"/usr/share/applications/AmneziaVPN.desktop";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0)
        osr_warn("failed to install the AmneziaVPN desktop entry");
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.png";
    argv[4] = (char *)"/usr/share/pixmaps/AmneziaVPN.png";
    if (osr_run_root(argv) != 0)
        osr_warn("failed to install the AmneziaVPN icon");

    /* The .desktop and the rice autostart run `AmneziaVPN`; lib/pkg.c probes
     * `amneziavpn`. */
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sf";
    argv[2] = (char *)"/opt/AmneziaVPN/bin/AmneziaVPN";
    argv[3] = (char *)"/usr/local/bin/AmneziaVPN";
    argv[4] = NULL;
    (void)osr_run_root(argv);
    argv[3] = (char *)"/usr/local/bin/amneziavpn";
    (void)osr_run_root(argv);
}

/* amnezia_service -- install and enable the privileged helper the client
 * talks to. Upstream ships a systemd unit only, so other inits get a
 * warning. */
static void amnezia_service(void) {
    char *argv[6];

    if (strcmp(osr_mod_init(), "systemd") != 0) {
        osr_warnf(
            "AmneziaVPN ships a systemd unit only - the background service is not "
            "enabled on %s",
            osr_mod_init());
        return;
    }
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0644";
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.service";
    argv[4] = (char *)"/etc/systemd/system/AmneziaVPN.service";
    argv[5] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"daemon-reload";
    argv[2] = NULL;
    (void)osr_run_root(argv);
    (void)osr_service_enable("AmneziaVPN");
}

/* provide_amneziavpn_source -- build the client from source, the fallback
 * of provide_amneziavpn. cmake is driven directly: upstream's
 * deploy/build.sh finds only an installer-layout Qt, never a distro Qt6, and
 * installs nothing. Heavy, a real-desktop concern (§9): linking peaks above
 * 24 GB RSS, so OSR_BUILD_JOBS caps parallelism (default 1). */
static int provide_amneziavpn_source(void) {
    /* Qt 6.10+ with the components client/ and service/ ask for. No
     * qt6-webengine: nothing links it now and it is the single largest dep. */
    static const char *const deps[] = { "build",
                                        "cmake",
                                        "git",
                                        "conan",
                                        "openssl",
                                        "qt6-base",
                                        "qt6-declarative",
                                        "qt6-svg",
                                        "qt6-tools",
                                        "qt6-5compat",
                                        "qt6-remoteobjects",
                                        "qt6-wayland",
                                        NULL };
    Str src;

    /* The caller probes `amneziavpn` (§2); a prebuilt install may have left
     * only `AmneziaVPN`. */
    if (osr_have_cmd("AmneziaVPN")) {
        osr_info("AmneziaVPN already installed - skipping the source build");
        return 1;
    }
    if (strcmp(arch(), "x86_64") != 0)
        osr_warnf(
            "AmneziaVPN upstream builds/tests x86_64 only - building on %s anyway",
            arch());
    pkg(deps);

    str_init(&src);
    str_addzz(&src, osr_tmpdir(), "/osr-amneziavpn-src", (const char *)NULL);
    amnezia_checkout(src.p);
    amnezia_build(src.p);
    amnezia_place_files();
    amnezia_service();
    (void)osr_rm_rf_user(src.p);

    str_free(&src);
    return 1;
}

/* --- GPaste --------------------------------------------------------------
 * GPaste is versioned against GNOME Shell (v50.x speaks the Shell 50
 * extension API, v45.x 45's), so the right tag is the newest one whose major
 * matches the running gnome-shell. Source is the only route on Debian/Ubuntu:
 * resolute ships 45.3 with metadata.json merely widened to "50", and the
 * Shell refuses its GrabAccelerators call, so the daemon falls back to
 * polling X selections (a flickering selection) and a Wayland session gets
 * no clipboard history at all.
 *
 * The prefix is /usr: GIRepository searches the libdir gobject-introspection
 * was built with plus $GI_TYPELIB_PATH, never XDG_DATA_DIRS, so under
 * /usr/local the extension dies on `Typelib file ... not found`. */
#define GPASTE_REPO "Keruspe/GPaste"

/* first_major -- the major version out of a "<words> <version>" line: the
 * last word up to its first dot; 0 when there is none. */
static int first_major(Str *out, const char *text) {
    const char *last = text;
    const char *p;

    for (p = text; *p != '\0'; p++) {
        if (*p == ' ') last = p + 1;
    }
    if (*last == '\0') return 0;
    str_reset(out);
    while (*last != '\0' && *last != '.' && !is_space(*last))
        str_addc(out, *last++);
    return out->len > 0;
}

/* tool_major -- first_major of the first line `<tool> <arg>` prints; 0 when
 * the tool is missing or prints none. */
static int tool_major(Str *out, const char *tool, const char *arg) {
    Str raw;
    char *argv[3];
    size_t pos = 0;
    Line l;
    int ok = 0;

    if (!osr_have_cmd(tool)) return 0;
    str_init(&raw);
    argv[0] = (char *)tool;
    argv[1] = (char *)arg;
    argv[2] = NULL;
    if (osr_run_capture(argv, &raw)
        && next_line(str_text(&raw), raw.len, &pos, &l)) {
        Str line;
        str_init(&line);
        str_add(&line, l.start, l.len);
        ok = first_major(out, str_text(&line));
        str_free(&line);
    }
    str_free(&raw);
    return ok;
}

/* gpaste_typelib_ok -- does GPaste-2.typelib sit in a system libdir
 * GIRepository searches: the multiarch one, lib64 or lib? */
static int gpaste_typelib_ok(void) {
    struct utsname u;
    Str path;
    int ok = 0;
    size_t i;

    if (uname(&u) != 0) u.machine[0] = '\0';
    for (i = 0; i < 3 && !ok; i++) {
        str_init(&path);
        str_addz(&path, "/usr/lib");
        if (i == 0) {
            str_addc(&path, '/');
            str_addz(&path, u.machine);
            str_addz(&path, "-linux-gnu");
        } else if (i == 1) {
            str_addz(&path, "64");
        }
        str_addz(&path, "/girepository-1.0/GPaste-2.typelib");
        ok = file_exists(str_text(&path));
        str_free(&path);
    }
    return ok;
}

/* gpaste_tag -- newest upstream tag on that GNOME major (v50.7), falling back
 * to the newest tag overall if the major is not covered yet. 0 when neither
 * resolves. */
static int gpaste_tag(Str *out, const char *major) {
    Str want;
    int ok;

    str_init(&want);
    str_setz(&want, "v", major, ".", (const char *)NULL);
    ok = newest_tag(out, GPASTE_REPO, want.p)
         || osr_github_latest_quiet(out, GPASTE_REPO);
    str_free(&want);
    return ok;
}

/* gpaste_remove_distro -- apt-get remove the installed distro GPaste
 * packages: they own the same D-Bus names, schema and extension UUID as the
 * build, and with two the Shell loads either copy. Only warns. */
static void gpaste_remove_distro(void) {
    /* Over 40 lines: query dpkg, then split its answer into an argv. */
    static const char *const names[] = { "gpaste-2",
                                         "libgpaste-2",
                                         "libgpaste-2-common",
                                         "gir1.2-gpaste-2",
                                         "gnome-shell-extension-gpaste",
                                         NULL };
    Str raw, installed;
    char *argv[10];
    size_t i, argc = 0, pos = 0;
    Line l;

    if (!osr_have_cmd("dpkg-query")) return;
    argv[argc++] = (char *)"dpkg-query";
    argv[argc++] = (char *)"-W";
    argv[argc++] = (char *)"-f";
    argv[argc++] = (char *)"${Package} ${Status}\n";
    for (i = 0; names[i] != NULL; i++) argv[argc++] = (char *)names[i];
    argv[argc] = NULL;

    str_init(&raw);
    (void)osr_run_capture(argv, &raw);
    str_init(&installed);
    while (next_line(str_text(&raw), raw.len, &pos, &l)) {
        static const char tail[] = " install ok installed";
        if (l.len > sizeof(tail) - 1
            && strncmp(l.start + l.len - (sizeof(tail) - 1), tail,
                       sizeof(tail) - 1)
                   == 0) {
            if (installed.len > 0) str_addc(&installed, ' ');
            str_add(&installed, l.start, l.len - (sizeof(tail) - 1));
        }
    }
    str_free(&raw);

    if (installed.len > 0) {
        char **rm = (char **)calloc(installed.len + 5, sizeof(char *));
        size_t n = 0;
        char *p = installed.p;
        if (rm == NULL) osr_die_oom();
        osr_infof("removing the distro GPaste (%s )", str_text(&installed));
        rm[n++] = (char *)"apt-get";
        rm[n++] = (char *)"remove";
        rm[n++] = (char *)"-y";
        while (*p != '\0') {
            while (*p == ' ') *p++ = '\0';
            if (*p == '\0') break;
            rm[n++] = p;
            while (*p != '\0' && *p != ' ') p++;
        }
        rm[n] = NULL;
        if (osr_run_root(rm) != 0)
            osr_warn(
                "could not remove the distro GPaste - the build may collide with it");
        free(rm);
    }
    str_free(&installed);
}

/* gpaste_clear_usr_local -- delete a GPaste installed under /usr/local, which
 * cannot find its typelib yet shadows the /usr build on PATH and in
 * XDG_DATA_DIRS. Every path GPaste installs carries "gpaste" in its name,
 * which keeps the delete narrow. */
static void gpaste_clear_usr_local(void) {
    static const char *const dirs[] = { "bin",     "libexec", "lib",
                                        "include", "share",   NULL };
    size_t i;

    if (access("/usr/local/bin/gpaste-client", X_OK) != 0) return;
    osr_info(
        "removing the earlier /usr/local GPaste (wrong prefix for the typelib)");
    for (i = 0; dirs[i] != NULL; i++) {
        Str path;
        char *argv[11];

        str_init(&path);
        str_addzz(&path, "/usr/local/", dirs[i], (const char *)NULL);
        if (dir_exists(str_text(&path))) {
            argv[0] = (char *)"find";
            argv[1] = path.p;
            argv[2] = (char *)"-iname";
            argv[3] = (char *)"*gpaste*";
            argv[4] = (char *)"-depth";
            argv[5] = (char *)"-exec";
            argv[6] = (char *)"rm";
            argv[7] = (char *)"-rf";
            argv[8] = (char *)"{}";
            argv[9] = (char *)"+";
            argv[10] = NULL;
            (void)osr_run_root_quiet(argv);
        }
        str_free(&path);
    }
}

/* provide_gpaste -- build GPaste from source on the branch matching
 * gnome-shell. It compares versions itself (§2), and counts an install whose
 * typelib is not findable as none, so a wrong-prefix box gets repaired.
 * -Dvapi=false drops valac; introspection stays on, since the extension
 * imports GPaste through it, and so does the X keybinder fallback. */
static int provide_gpaste(void) {
    /* Over 40 lines: resolve the tag, fetch, then meson in three steps. */
    static const char *const deps[] = { "build", "gpaste-build-deps", NULL };
    Str major, have, tag, tmp, tar_path, url, src, bld, pc, libdir, jobs;
    struct utsname u;
    char *argv[16];

    str_initv(&major, &have, &tag, (Str *)NULL);
    if (!tool_major(&major, "gnome-shell", "--version"))
        osr_die(
            "gnome-shell not found - GPaste is a GNOME Shell clipboard manager");

    /* Without its typelib the extension is dead, whatever the version. */
    if (gpaste_typelib_ok())
        (void)tool_version(&have, "gpaste-client", "version");
    if (!gpaste_tag(&tag, str_text(&major))) {
        if (atol(str_text(&have)) != atol(str_text(&major)))
            osr_die("failed to resolve a GPaste release for GNOME Shell %s",
                    str_text(&major));
        osr_warnf("could not look up GPaste releases - keeping GPaste %s",
                  str_text(&have));
        str_freev(&major, &have, &tag, (Str *)NULL);
        return 1;
    }
    if (!version_plan("GPaste", str_text(&have), tag_bare(&tag))) {
        str_freev(&major, &have, &tag, (Str *)NULL);
        return 1;
    }
    osr_infof("building GPaste %s for GNOME Shell %s", str_text(&tag),
              str_text(&major));

    gpaste_remove_distro();
    gpaste_clear_usr_local();
    pkg(deps);

    str_initv(&tmp, &tar_path, &url, &src, &bld, &pc, &libdir, &jobs,
              (Str *)NULL);
    if (!make_tmp_dir(&tmp)) osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/gpaste.tar.gz", (const char *)NULL);
    str_addz(&url, "https://github.com/" GPASTE_REPO "/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to download GPaste %s", str_text(&tag));
    }
    if (!unpack(tar_path.p, tmp.p)) {
        rm_rf(str_text(&tmp));
        osr_die("failed to extract GPaste %s", str_text(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/GPaste-", tag_bare(&tag),
              (const char *)NULL);
    {
        Str meson;
        int ok;
        str_init(&meson);
        str_addzz(&meson, str_text(&src), "/meson.build", (const char *)NULL);
        ok = file_exists(str_text(&meson));
        str_free(&meson);
        if (!ok) {
            rm_rf(str_text(&tmp));
            osr_die(
                "no meson.build in the GPaste tarball - its layout changed");
        }
    }
    str_addzz(&bld, str_text(&src), "/build", (const char *)NULL);

    /* The multiarch libdir only where the system has one: the typelib must
     * land beside the system's own. */
    if (uname(&u) == 0) {
        Str probe;
        str_init(&probe);
        str_addzz(&probe, "/usr/lib/", u.machine, "-linux-gnu",
                  (const char *)NULL);
        if (dir_exists(str_text(&probe))) {
            str_addzz(&libdir, "--libdir=lib/", u.machine, "-linux-gnu",
                      (const char *)NULL);
        }
        str_free(&probe);
    }

    pkgconfig_env(&pc);
    {
        size_t n = 0;
        argv[n++] = (char *)"env";
        argv[n++] = pc.p;
        argv[n++] = (char *)"meson";
        argv[n++] = (char *)"setup";
        argv[n++] = bld.p;
        argv[n++] = src.p;
        argv[n++] = (char *)"--prefix=/usr";
        if (libdir.len > 0) argv[n++] = libdir.p;
        argv[n++] = (char *)"--buildtype=release";
        argv[n++] = (char *)"-Dvapi=false";
        argv[n++] = (char *)"-Ddbus-services-dir=/usr/share/dbus-1/services";
        argv[n++] = (char *)"-Dcontrol-center-keybindings-dir="
                            "/usr/share/gnome-control-center/keybindings";
        argv[n++] = (char *)"-Dsystemd-user-unit-dir=/usr/lib/systemd/user";
        argv[n] = NULL;
        if (osr_run(argv) != 0) {
            rm_rf(str_text(&tmp));
            osr_die("GPaste meson configure failed");
        }
    }
    build_jobs(&jobs);
    argv[0] = (char *)"meson";
    argv[1] = (char *)"compile";
    argv[2] = (char *)"-C";
    argv[3] = bld.p;
    argv[4] = (char *)"-j";
    argv[5] = jobs.p;
    argv[6] = NULL;
    if (osr_run(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("GPaste build failed");
    }
    argv[0] = (char *)"meson";
    argv[1] = (char *)"install";
    argv[2] = (char *)"-C";
    argv[3] = bld.p;
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        rm_rf(str_text(&tmp));
        osr_die("GPaste install failed");
    }
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    rm_rf(str_text(&tmp));

    str_freev(&major, &have, &tag, &tmp, &tar_path, &url, &src, &bld, &pc,
              &libdir, &jobs, (Str *)NULL);
    if (!osr_have_cmd("gpaste-client"))
        osr_die("GPaste installed but gpaste-client is not on PATH");
    return 1;
}

/* --- the registry ---------------------------------------------------- */

static const Builder builders[] = {
    { "provide_yazi_bin", provide_yazi_bin, 1, 0 },
    { "provide_chafa", provide_chafa, 1, 0 },
    { "provide_ueberzugpp", provide_ueberzugpp, 1, 0 },
    { "provide_paru", provide_paru, 0, 0 },
    { "provide_zig", provide_zig, 1, 0 },
    { "provide_ghostty_copr", provide_ghostty_copr, 0, 0 },
    { "provide_ghostty_deb", provide_ghostty_deb, 0, 0 },
    { "provide_ghostty", provide_ghostty, 1, 0 },
    { "provide_wezterm", provide_wezterm, 0, 0 },
    { "provide_gh_apt", provide_gh_apt, 0, 0 },
    { "provide_btop_tarball", provide_btop_tarball, 1, 0 },
    { "provide_lsd_tarball", provide_lsd_tarball, 1, 0 },
    { "provide_fzf", provide_fzf, 1, 0 },
    { "provide_fastfetch_tarball", provide_fastfetch_tarball, 1, 0 },
    { "provide_fastfetch_deb", provide_fastfetch_deb, 1, 0 },
    { "provide_fastfetch_ppa", provide_fastfetch_ppa, 0, 0 },
    { "provide_firefox_mozilla", provide_firefox_mozilla, 0, 0 },
    { "provide_lsd_deb", provide_lsd_deb, 1, 0 },
    { "provide_thunderbird_tarball", provide_thunderbird_tarball, 1, 0 },
    { "provide_yandex_browser", provide_yandex_browser, 0, 0 },
    { "provide_proteus", provide_proteus, 0, 0 },
    { "provide_betterlockscreen", provide_betterlockscreen, 1, 0 },
    { "provide_autotiling", provide_autotiling, 0, 0 },
    { "provide_tcc", provide_tcc, 0, 0 },
    { "provide_datagrip", provide_datagrip, 1, 0 },
    { "provide_telegram", provide_telegram, 1, 0 },
    { "provide_sqldeveloper", provide_sqldeveloper, 1, 0 },
    { "provide_yandex_browser_deb", provide_yandex_browser_deb, 1, 0 },
    { "provide_zen_browser", provide_zen_browser, 1, 0 },
    { "provide_clang_format", provide_clang_format, 0, 0 },
    { "provide_llvm", provide_llvm, 1, 0 },
    { "provide_clang_format_23", provide_clang_format_23, 1, 0 },
    { "provide_amneziavpn", provide_amneziavpn, 0, 0 },
    { "provide_gpaste", provide_gpaste, 1, 0 }
};

#else /* _WIN32 */

/* ===========================================================================
 * 3. the Windows builders, and the toolkit under them
 *
 * Everything here writes under %LOCALAPPDATA%\osr and changes PATH in HKCU,
 * so a builder needs no elevation unless it runs a system-wide installer
 * (osr_run_installer) and says so in the registry. Every path and command is
 * composed with bounded joins rather than sprintf: a truncated path is a
 * command that acts on the wrong file.
 * ======================================================================== */

/* join_bounded -- the NULL-terminated pieces concatenated into dst; 0 and an
 * empty dst when they do not fit. */
static int join_bounded(char *dst, unsigned long dst_sz, const char *first,
                        ...) {
    va_list ap;
    const char *piece;
    unsigned long len;

    dst[0] = '\0';
    len = 0;

    va_start(ap, first);
    for (piece = first; piece != NULL; piece = va_arg(ap, const char *)) {
        unsigned long piece_len = (unsigned long)strlen(piece);
        if (len + piece_len >= dst_sz) {
            va_end(ap);
            dst[0] = '\0';
            return 0;
        }
        memcpy(dst + len, piece, piece_len + 1);
        len += piece_len;
    }
    va_end(ap);

    return 1;
}

/* appdata_dir -- %LOCALAPPDATA%\osr\<sub>\<name> into out (USERPROFILE's
 * AppData\Local when LOCALAPPDATA is unset); 0 when it cannot be composed.
 * Per-user by construction: no Program Files, no HKLM, no admin. */
static int appdata_dir(const char *sub, const char *name, char *out,
                       unsigned long out_sz) {
    char base[MAX_PATH];

    if (GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof(base))
        == 0) {
        if (GetEnvironmentVariableA("USERPROFILE", base, (DWORD)sizeof(base))
            == 0)
            return 0;
        if (!osr_append_bounded(base, sizeof(base), "\\AppData\\Local"))
            return 0;
    }
    return join_bounded(out, out_sz, base, "\\osr\\", sub, "\\", name,
                        (const char *)NULL);
}

int osr_bin_dir(const char *name, char *out, unsigned long out_sz) {
    return appdata_dir("bin", name, out, out_sz);
}

int osr_src_dir(const char *name, char *out, unsigned long out_sz) {
    return appdata_dir("src", name, out, out_sz);
}

int osr_artifact_url(const char *source, char *url_out, unsigned long url_sz) {
    /* Over 40 lines: split the gh: source, query the API, pick the asset. */
    char api[300];
    char repo[200];
    const char *pattern;
    const char *sep;
    char *json;
    unsigned long json_len;
    int ok;

    if (strncmp(source, "gh:", 3) != 0)
        return osr_copy_bounded(url_out, url_sz, source);

    sep = strchr(source + 3, ':');
    if (sep == NULL) {
        osr_warnf("source '%s' is missing its asset pattern", source);
        return 0;
    }
    if ((unsigned long)(sep - (source + 3)) >= sizeof(repo)) return 0;
    memcpy(repo, source + 3, (unsigned long)(sep - (source + 3)));
    repo[sep - (source + 3)] = '\0';
    pattern = sep + 1;

    if (!join_bounded(api, sizeof(api), "https://api.github.com/repos/", repo,
                      "/releases/latest", (const char *)NULL))
        return 0;

    json = NULL;
    json_len = 0;
    if (osr_fetch_to_buffer(api, &json, &json_len) != OSR_NET_OK
        || json == NULL) {
        osr_warnf("could not reach %s to find the latest release", api);
        return 0;
    }

    ok = osr_pick_release_asset(json, pattern, url_out, url_sz);
    free(json);

    if (!ok)
        osr_warnf("no asset matching '%s' in the latest %s release", pattern,
                  repo);
    return ok;
}

int osr_fetch_artifact(const char *url, char *path_out, unsigned long path_sz) {
    char temp_dir[MAX_PATH];
    char filename[MAX_PATH];

    osr_url_filename(url, filename, sizeof(filename));
    if (filename[0] == '\0') {
        osr_warnf("nothing to download -- no filename in %s", url);
        return 0;
    }

    if (GetTempPathA((DWORD)sizeof(temp_dir), temp_dir) == 0) return 0;
    if (!join_bounded(path_out, path_sz, temp_dir, filename,
                      (const char *)NULL))
        return 0;

    if (osr_download(url, path_out) != OSR_NET_OK) {
        osr_warnf("download failed: %s", url);
        return 0;
    }
    return 1;
}

int osr_unzip(const char *archive, const char *dest_dir) {
    char cmd[1600];
    char desc[300];
    OsrExtract ex;

    /* Expand-Archive on PowerShell 5+, else Shell.Application, in one
     * command so a single step covers both. */
    if (!join_bounded(cmd, sizeof(cmd),
                      "powershell -NoProfile -ExecutionPolicy Bypass -Command "
                      "\"$ErrorActionPreference='Stop'; "
                      "New-Item -ItemType Directory -Force -Path '",
                      dest_dir,
                      "' | Out-Null; try { Expand-Archive -LiteralPath '",
                      archive, "' -DestinationPath '", dest_dir,
                      "' -Force } catch { $s = New-Object -ComObject "
                      "Shell.Application; $s.NameSpace('",
                      dest_dir, "').CopyHere($s.NameSpace('", archive,
                      "').Items(), 16) }\"", (const char *)NULL))
        return 0;

    (void)join_bounded(desc, sizeof(desc), "extracting ", osr_basename(archive),
                       (const char *)NULL);
    if (osr_run_step_cmd(desc, cmd) == 0) return 1;

    /* Windows XP with no PowerShell, whose Shell.Application refuses a .zip
     * it did not write: lib/archive.c carries its own zip reader. */
    osr_extract_init(&ex);
    ex.archive = archive;
    ex.dest_dir = dest_dir;
    ex.allow_system = 0;
    return osr_extract(&ex);
}

int osr_find_exe_dir(const char *root, const char *exe_name, int depth,
                     char *out, unsigned long out_sz) {
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char pattern[MAX_PATH];
    char child[MAX_PATH];
    int found;

    if (depth < 0) return 0;
    if (!join_bounded(pattern, sizeof(pattern), root, "\\*",
                      (const char *)NULL))
        return 0;

    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;

    found = 0;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (!join_bounded(child, sizeof(child), root, "\\", fd.cFileName,
                          (const char *)NULL))
            continue;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (osr_find_exe_dir(child, exe_name, depth - 1, out, out_sz)) {
                found = 1;
                break;
            }
        } else if (_stricmp(fd.cFileName, exe_name) == 0) {
            found = osr_copy_bounded(out, out_sz, root);
            break;
        }
    } while (FindNextFileA(h, &fd));

    FindClose(h);
    return found;
}

int osr_place_binary(const char *src_file, const char *dest_dir,
                     const char *exe_name) {
    char dest[MAX_PATH];

    if (!join_bounded(dest, sizeof(dest), dest_dir, "\\", exe_name,
                      (const char *)NULL))
        return 0;
    if (!osr_copy_file(src_file, dest)) {
        osr_warnf("failed to place %s", dest);
        return 0;
    }
    return 1;
}

/* path_contains -- is dir already one of the ';'-separated entries in
 * path_value? Case-insensitive, and a trailing backslash does not make an
 * entry different, so a re-run does not append a second copy. */
static int path_contains(const char *path_value, const char *dir) {
    const char *p = path_value;
    unsigned long dir_len = (unsigned long)strlen(dir);

    while (*p != '\0') {
        const char *end = strchr(p, ';');
        unsigned long len =
            (end != NULL) ? (unsigned long)(end - p) : (unsigned long)strlen(p);

        while (len > 0 && p[len - 1] == '\\') len--;
        if (len == dir_len && _strnicmp(p, dir, len) == 0) return 1;

        if (end == NULL) break;
        p = end + 1;
    }
    return 0;
}

void osr_add_to_path(const char *dir) {
    /* Over 40 lines: the registry value, then this process's copy. */
    HKEY key;
    DWORD type;
    DWORD len;
    char current[8192];
    char updated[8192];
    char process_path[16384];

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Environment", 0,
                      KEY_READ | KEY_SET_VALUE, &key)
        == ERROR_SUCCESS) {
        current[0] = '\0';
        type = REG_EXPAND_SZ;
        len = (DWORD)sizeof(current) - 1;

        if (RegQueryValueExA(key, "Path", NULL, &type, (BYTE *)current, &len)
            == ERROR_SUCCESS) {
            if (len >= sizeof(current)) len = (DWORD)sizeof(current) - 1;
            current[len] = '\0';
        } else {
            current[0] = '\0';
            type = REG_EXPAND_SZ;
        }
        if (type != REG_SZ && type != REG_EXPAND_SZ) type = REG_EXPAND_SZ;

        if (!path_contains(current, dir)
            && join_bounded(updated, sizeof(updated), current,
                            current[0] == '\0' ? "" : ";", dir,
                            (const char *)NULL)) {
            if (RegSetValueExA(key, "Path", 0, type, (const BYTE *)updated,
                               (DWORD)strlen(updated) + 1)
                == ERROR_SUCCESS) {
                /* Running shells keep the old PATH until told. */
                SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                                    (LPARAM) "Environment", SMTO_ABORTIFHUNG,
                                    1000, NULL);
            }
        }
        RegCloseKey(key);
    }

    if (GetEnvironmentVariableA("Path", process_path,
                                (DWORD)sizeof(process_path))
        > 0) {
        if (!path_contains(process_path, dir)
            && strlen(process_path) + 1 + strlen(dir) < sizeof(process_path)) {
            strcat(process_path, ";");
            strcat(process_path, dir);
            SetEnvironmentVariableA("Path", process_path);
        }
    }
}

int osr_run_installer(osr_artifact_kind kind, const char *file,
                      const char *args, const char *name) {
    char cmd[900];
    char desc[300];
    int ok;

    if (!osr_is_admin()
        && !osr_elevate_now("this package installs through a system-wide "
                            "installer, which needs Administrator rights.")) {
        osr_warnf("%s needs Administrator to run its installer -- skipped",
                  name);
        return 0;
    }

    if (kind == OSR_ARTIFACT_MSI) {
        /* /norestart: a package must never reboot the machine out from
         * under a rice that is still running. */
        ok = join_bounded(cmd, sizeof(cmd), "msiexec /i \"", file,
                          "\" /qn /norestart", (const char *)NULL);
    } else {
        ok = join_bounded(cmd, sizeof(cmd), "\"", file, "\"",
                          (args != NULL && args[0] != '\0') ? " " : "",
                          args != NULL ? args : "", (const char *)NULL);
    }
    if (!ok) return 0;

    (void)join_bounded(desc, sizeof(desc), name,
                       ": running the vendor installer", (const char *)NULL);
    return osr_run_step_cmd(desc, cmd) == 0;
}

int osr_run_install_script(const char *url, const char *name) {
    char cmd[900];
    char desc[300];

    /* `irm <url> | iex` is what a vendor means by "paste this line into a
     * shell": fetch to stdout, pipe to the interpreter. */
    if (!join_bounded(
            cmd, sizeof(cmd),
            "powershell -NoProfile -ExecutionPolicy Bypass -Command \"irm ",
            url, " | iex\"", (const char *)NULL))
        return 0;

    (void)join_bounded(desc, sizeof(desc), name,
                       ": running the vendor install script",
                       (const char *)NULL);
    if (osr_run_step_cmd(desc, cmd) != 0) return 0;
    osr_pkg_refresh();
    return 1;
}

int osr_install_artifact(const char *spec, const char *name,
                         const char *test_command) {
    /* Over 40 lines: resolve, fetch, then one branch per artifact kind. */
    char source[600];
    char args[200];
    char url[600];
    char filename[MAX_PATH];
    char download_path[MAX_PATH];
    char dest_dir[MAX_PATH];
    char exe_dir[MAX_PATH];
    char exe_name[MAX_PATH];
    osr_artifact_kind kind;

    if (!osr_parse_artifact_spec(spec, &kind, args, sizeof(args), source,
                                 sizeof(source))) {
        osr_warnf("artifact spec for %s is malformed: %s", name, spec);
        return 0;
    }
    if (!osr_artifact_url(source, url, sizeof(url))) return 0;
    if (!osr_bin_dir(name, dest_dir, sizeof(dest_dir))) {
        osr_warnf("cannot determine %%LOCALAPPDATA%% -- no place to install %s",
                  name);
        return 0;
    }

    osr_infof("%s: fetching %s", name, url);
    if (!osr_fetch_artifact(url, download_path, sizeof(download_path)))
        return 0;

    osr_url_filename(url, filename, sizeof(filename));
    if (!join_bounded(exe_name, sizeof(exe_name), test_command, ".exe",
                      (const char *)NULL))
        return 0;

    /* For a gh: source only the downloaded file's name can tell the kind. */
    if (kind == OSR_ARTIFACT_AUTO) kind = osr_artifact_kind_of_file(filename);
    if (kind == OSR_ARTIFACT_AUTO) {
        osr_warnf(
            "%s: downloaded '%s', whose kind is not recognised -- name it "
            "explicitly (zip:/exe:/msi:/setup,<switches>:)",
            name, filename);
        return 0;
    }

    if (kind == OSR_ARTIFACT_MSI || kind == OSR_ARTIFACT_SETUP) {
        /* A vendor installer decides its own layout: nothing to place. */
        if (!osr_run_installer(kind, download_path, args, name)) return 0;

        osr_pkg_refresh();
        if (osr_have_cmd(test_command)) return 1;

        osr_warnf(
            "%s: the installer reported success but '%s' is not on PATH yet -- "
            "open a new shell",
            name, test_command);
        return 1;
    }

    if (kind == OSR_ARTIFACT_ZIP) {
        if (!osr_unzip(download_path, dest_dir)) {
            osr_warnf("could not extract %s", filename);
            return 0;
        }
        if (!osr_find_exe_dir(dest_dir, exe_name, 3, exe_dir,
                              sizeof(exe_dir))) {
            osr_warnf("%s not found anywhere in %s", exe_name, filename);
            return 0;
        }
    } else {
        /* A portable .exe is named for the build (posh-windows-amd64.exe),
         * so it is placed under the command's name. */
        if (!osr_place_binary(download_path, dest_dir, exe_name)) return 0;
        strcpy(exe_dir, dest_dir);
    }

    osr_add_to_path(exe_dir);

    if (osr_have_cmd(test_command)) return 1;

    osr_warnf("%s was placed in %s but '%s' still does not resolve", name,
              exe_dir, test_command);
    return 0;
}

/* wezterm_prepare_source -- a buildable checkout in src: a fresh clone with
 * submodules, or the one a failed build kept, which a retry resumes. 1 on
 * success; warns and returns 0 on failure. */
static int wezterm_prepare_source(const char *src) {
    char cmd[OSR_CMD_MAX];
    char marker[OSR_PATH_MAX];

    if (!join_bounded(marker, sizeof(marker), src, "\\Cargo.toml",
                      (const char *)NULL))
        return 0;

    if (file_exists(marker)) {
        osr_infof(
            "reusing the existing wezterm checkout (%s) -- rebuild is incremental",
            src);
    } else {
        /* --branch=main as upstream documents; the submodules are vendored
         * deps, not optional. */
        if (!join_bounded(cmd, sizeof(cmd),
                          "git clone --depth=1 --branch=main --recursive "
                          "https://github.com/wezterm/wezterm.git \"",
                          src, "\"", (const char *)NULL))
            return 0;
        if (osr_run_step_cmd("cloning wezterm", cmd) != 0) {
            osr_warnf("failed to clone wezterm");
            return 0;
        }
    }

    /* Also for a reused checkout: a clone interrupted in its submodules
     * looks complete but will not build. */
    if (!join_bounded(cmd, sizeof(cmd), "git -C \"", src,
                      "\" submodule update --init --recursive",
                      (const char *)NULL))
        return 0;
    if (osr_run_step_cmd("wezterm submodules", cmd) != 0) {
        osr_warnf("wezterm submodule checkout failed");
        return 0;
    }

    return 1;
}

/* provide_wezterm -- build WezTerm from source with cargo, the same recipe
 * as the POSIX builder of that name, for arm64, where upstream publishes no
 * build (windows.map sends x86_64 to winget). Its prerequisites come through
 * the map: git, the MSVC Rust toolchain upstream requires, and Strawberry
 * Perl for OpenSSL's build. */
static int provide_wezterm(void) {
    /* Over 40 lines: prerequisites, checkout, build, then placement. */
    /* All three: wezterm.exe alone would look installed and not work. */
    static const char *const binaries[3] = { "wezterm.exe", "wezterm-gui.exe",
                                             "wezterm-mux-server.exe" };
    char src[OSR_PATH_MAX];
    char bin_dir[OSR_PATH_MAX];
    char built[OSR_PATH_MAX];
    char cmd[OSR_CMD_MAX];
    unsigned long i;
    int placed;

    /* cargo, not rustup, is what the build needs on PATH. */
    if (!osr_pkg_need("git", "git")) {
        osr_warnf("wezterm needs git to fetch its source");
        return 0;
    }
    if (!osr_pkg_need("rustup", "cargo")) {
        osr_warnf("wezterm needs the Rust toolchain (rustup) to build");
        return 0;
    }
    if (!osr_pkg_need("strawberryperl", "perl")) {
        osr_warnf("wezterm needs Strawberry Perl to build OpenSSL");
        return 0;
    }

    if (!osr_src_dir("wezterm", src, sizeof(src))) return 0;
    if (!osr_bin_dir("wezterm", bin_dir, sizeof(bin_dir))) return 0;

    if (!wezterm_prepare_source(src)) return 0;

    if (!join_bounded(cmd, sizeof(cmd),
                      "cargo build --release --manifest-path \"", src,
                      "\\Cargo.toml\"", (const char *)NULL))
        return 0;
    if (osr_run_step_cmd("compiling wezterm (this takes a while)", cmd) != 0) {
        osr_warnf(
            "wezterm build failed (checkout kept at %s -- rerun to resume)",
            src);
        return 0;
    }

    placed = 0;
    for (i = 0; i < 3; i++) {
        if (!join_bounded(built, sizeof(built), src, "\\target\\release\\",
                          binaries[i], (const char *)NULL))
            continue;
        if (!file_exists(built)) continue;
        if (osr_place_binary(built, bin_dir, binaries[i])) placed++;
    }

    if (placed == 0) {
        osr_warnf(
            "wezterm compiled but no binaries turned up in %s\\target\\release "
            "(checkout kept -- rerun to resume)",
            src);
        return 0;
    }

    osr_add_to_path(bin_dir);

    if (!osr_have_cmd("wezterm")) {
        osr_warnf(
            "wezterm was built into %s but 'wezterm' still does not resolve",
            bin_dir);
        return 0;
    }

    if (join_bounded(cmd, sizeof(cmd), "rmdir /s /q \"", src, "\"",
                     (const char *)NULL)) {
        osr_run_step_cmd("removing the wezterm build tree", cmd);
    }

    osr_successf("  %-14s built from source (%d binaries)", "wezterm", placed);
    return 1;
}

/* --- the registry ---------------------------------------------------- */

static const Builder builders[] = { { "provide_wezterm", provide_wezterm, 0,
                                      0 } };

#endif /* _WIN32 */

/* --- the registry and the command, on both systems ------------------- */

#define BUILDER_COUNT (sizeof(builders) / sizeof(builders[0]))

/* lookup -- the registry row named fn, NULL when there is none. */
static const Builder *lookup(const char *fn) {
    size_t i;
    for (i = 0; i < BUILDER_COUNT; i++) {
        if (strcmp(builders[i].name, fn) == 0) return &builders[i];
    }
    return NULL;
}

int osr_build_has(const char *fn) { return lookup(fn) != NULL; }

int osr_build_upgrades(const char *fn) {
    const Builder *b = lookup(fn);
    return b != NULL && b->upgrades;
}

int osr_build_needs_admin(const char *fn) {
    const Builder *b = lookup(fn);
    return b != NULL && b->needs_admin;
}

int osr_build_run(const char *fn) {
    const Builder *b = lookup(fn);

    if (osr_theme_only()) return osr_theme_only_skip("provide_*");
    if (b == NULL) return 0;
    return b->fn();
}

/* build_usage -- the `osr build` usage on stderr; returns 2. */
static int build_usage(void) {
    fputs("usage: osr build <subcommand> [args]\n\n", stderr);
    fputs("  list             the builders this build carries\n", stderr);
    fputs("  has <fn>         whether a builder of that name exists\n", stderr);
    fputs("  run <fn>         run it\n", stderr);
    return 2;
}

int osr_build_main(int argc, char **argv) {
    size_t i;

    if (argc < 2) return build_usage();
    if (strcmp(argv[1], "list") == 0 && argc == 2) {
        for (i = 0; i < BUILDER_COUNT; i++) printf("%s\n", builders[i].name);
        return 0;
    }
    if (strcmp(argv[1], "has") == 0 && argc == 3)
        return osr_build_has(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "run") == 0 && argc == 3) {
        if (!osr_build_has(argv[2])) {
            fprintf(stderr, "osr build: no builder named '%s'\n", argv[2]);
            return 1;
        }
        return osr_build_run(argv[2]) ? 0 : 1;
    }
    return build_usage();
}
