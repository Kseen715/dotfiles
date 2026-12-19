/* lib/buildkit.c -- the POSIX toolkit the builders are written against:
 * temp dirs, unpacking, running in a directory as the right user, version
 * probes, release lookups and staged /opt installs. lib/buildkit.h declares
 * what the group files use; the rest stays static here.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "archive.h"
#include "buildkit.h"
#include "fetch.h"
#include "module.h"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

/* --- small local plumbing --------------------------------------------- */

int bld_make_tmp_dir(Str *out) {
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

void bld_rm_rf(const char *path) {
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

int bld_find_file(Str *out, const char *dir, const char *name) {
    return find_walk(out, dir, name, NULL, 64);
}

int bld_find_file_depth(Str *out, const char *dir, const char *name,
                        int depth) {
    return find_walk(out, dir, name, NULL, depth);
}

int bld_find_path(Str *out, const char *dir, const char *suffix) {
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

int bld_make_tmp_file(Str *out) {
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

void bld_refresh_desktop_db(const char *dir) {
    char *argv[3];
    if (!osr_have_cmd("update-desktop-database")) return;
    argv[0] = (char *)"update-desktop-database";
    argv[1] = (char *)dir;
    argv[2] = NULL;
    (void)osr_run_root_quiet(argv);
}

int bld_has_text(const char *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    size_t i;

    if (n > len) return 0;
    for (i = 0; i + n <= len; i++) {
        if (memcmp(hay + i, needle, n) == 0) return 1;
    }
    return 0;
}

int bld_unpack(const char *archive, const char *dir) {
    OsrExtract o;
    osr_extract_init(&o);
    o.archive = archive;
    o.dest_dir = dir;
    return osr_extract(&o);
}

int bld_unpack_root(const char *archive, const char *dir, int strip) {
    OsrExtract o;
    osr_extract_init(&o);
    o.archive = archive;
    o.dest_dir = dir;
    o.strip_components = strip;
    o.as_root = 1;
    return osr_extract(&o);
}

void bld_pkgconfig_env(Str *out) {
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

void bld_build_jobs(Str *out) {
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

void bld_jobs_flag(Str *out) {
    Str n;
    str_init(&n);
    bld_build_jobs(&n);
    str_setz(out, "-j", str_text(&n), (const char *)NULL);
    str_free(&n);
}

int bld_run_in_dir(const char *dir, As as, char *const argv[]) {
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

void bld_pkg(const char *const names[]) { (void)osr_pkg_install(names); }

void bld_read_stamp(Str *out, const char *path) {
    size_t len;
    char *text = slurp(path, &len);

    str_reset(out);
    if (text == NULL) return;
    str_add(out, text, len);
    str_trim_trailing(out, '\n');
    free(text);
}

void bld_link_bin(const char *target, const char *name) {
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

int bld_tool_version(Str *out, const char *tool, const char *arg) {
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

int bld_tool_version_2(Str *out, const char *tool) {
    Str full;
    const char *dot;
    int ok;

    str_init(&full);
    ok = bld_tool_version(&full, tool, "--version");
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

int bld_tool_at_least(const char *tool, const char *want) {
    Str have;
    int ok;
    str_init(&have);
    ok = bld_tool_version_2(&have, tool) && version_ge(str_text(&have), want);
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

int bld_version_plan(const char *name, const char *have, const char *want) {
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

int bld_release_plan(const char *name, const char *tool, const char *arg,
                     const char *want) {
    Str have;
    int todo;

    str_init(&have);
    (void)bld_tool_version(&have, tool, arg);
    todo = bld_version_plan(name, str_text(&have), want);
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
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/pkg.tar", (const char *)NULL);

    if (!osr_fetch_download(url, tar_path.p, 0)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to download %s", url);
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract %s", url);
    }
    if (!bld_find_file(&found, str_text(&tmp), bin)) {
        bld_rm_rf(str_text(&tmp));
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
    bld_rm_rf(str_text(&tmp));

    str_freev(&tmp, &tar_path, &found, &dest, (Str *)NULL);
    return ok;
}

int bld_install_zip_bins(const char *url, const char *const bins[]) {
    /* Over 40 lines: download, unpack, then install each binary. */
    Str tmp, zip_path, found, dest;
    char *argv[7];
    size_t i;
    int ok = 1;

    str_initv(&tmp, &zip_path, &found, &dest, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&zip_path, str_text(&tmp), "/pkg.zip", (const char *)NULL);

    if (!osr_fetch_download(url, zip_path.p, 0)) {
        osr_warnf("failed to download %s", url);
        ok = 0;
    }
    if (ok && !bld_unpack(zip_path.p, tmp.p)) {
        osr_warnf("failed to extract %s", url);
        ok = 0;
    }
    for (i = 0; ok && bins[i] != NULL; i++) {
        if (!bld_find_file(&found, str_text(&tmp), bins[i])) {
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
    bld_rm_rf(str_text(&tmp));

    str_freev(&tmp, &zip_path, &found, &dest, (Str *)NULL);
    return ok;
}

int bld_install_local_deb(const char *url, const char *deb, const char *what) {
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

void bld_tag_of(Str *out, const char *repo) {
    if (!osr_github_latest(out, repo))
        osr_die("failed to resolve the latest release of %s", repo);
}

const char *bld_arch(void) { return env_str("OSR_ARCH", ""); }
const char *bld_arch_deb(void) { return env_str("OSR_ARCH_DEB", ""); }

const char *bld_tag_bare(const Str *tag) {
    const char *t = str_text(tag);
    return t + (t[0] == 'v' ? 1 : 0);
}

void bld_gh_asset(Str *out, const char *repo, const Str *tag,
                  const char *asset) {
    str_setz(out, "https://github.com/", repo, "/releases/download/",
             str_text(tag), "/", asset, (const char *)NULL);
}

int bld_newest_tag(Str *out, const char *repo, const char *want) {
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

const char *bld_arch_map(const char *const pairs[], const char *what) {
    const char *a = bld_arch();
    size_t i;
    for (i = 0; pairs[i] != NULL; i += 2)
        if (strcmp(a, pairs[i]) == 0) return pairs[i + 1];
    osr_die("no %s release binary for arch %s", what, a);
    return NULL;
}

int bld_release_check(Str *tag, const char *repo, const char *name,
                      const char *tool) {
    Str have;
    int known;

    str_reset(tag);
    if (osr_github_latest_quiet(tag, repo))
        return bld_release_plan(name, tool, "--version", bld_tag_bare(tag));
    str_init(&have);
    known = bld_tool_version(&have, tool, "--version");
    if (known)
        osr_warnf("could not look up the latest %s release - keeping %s %s",
                  repo, name, str_text(&have));
    str_free(&have);
    if (!known) osr_die("failed to resolve the latest release of %s", repo);
    return 0;
}

/* --- staged /opt installs ------------------------------------------------
 * A vendor tree is staged inside the destination's parent rather than
 * $TMPDIR: the archives are up to a gigabyte and unpack to several, which a
 * tmpfs /tmp will not hold, and the swap is then a same-filesystem rename.
 * Who owns the installed tree is chosen per app: root where this builder is
 * the update path (DataGrip), the riced user where the app's own updater
 * writes into its tree (Telegram, Zen). */

int bld_stage_dir(Str *out, const char *parent, const char *what) {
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

void bld_rm_rf_root(const char *path) {
    char *argv[4];
    argv[0] = (char *)"rm";
    argv[1] = (char *)"-rf";
    argv[2] = (char *)path;
    argv[3] = NULL;
    (void)osr_run_root(argv);
}

void bld_opt_install_tree(const char *prefix, const char *url, long size,
                          const char *marker, const char *what) {
    Str tmp, archive, src, probe;
    char parent[OSR_PATH_MAX];
    char *argv[4];
    int ok;

    str_initv(&tmp, &archive, &src, &probe, (Str *)NULL);
    osr_dirname(prefix, parent, sizeof(parent));
    if (!bld_stage_dir(&tmp, parent, what))
        osr_die("failed to create a staging directory under %s", parent);
    base_of(&probe, url);
    str_setz(&archive, str_text(&tmp), "/", str_text(&probe),
             (const char *)NULL);
    if (!osr_fetch_download(url, archive.p, size)) {
        bld_rm_rf_root(str_text(&tmp));
        osr_die("failed to download %s", url);
    }
    ok = bld_unpack(archive.p, tmp.p);
    (void)unlink(str_text(&archive));
    if (ok) ok = first_subdir(&src, str_text(&tmp));
    if (ok) {
        str_setz(&probe, str_text(&src), "/", marker, (const char *)NULL);
        ok = file_exists(str_text(&probe));
    }
    if (!ok) {
        bld_rm_rf_root(str_text(&tmp));
        osr_die("the %s archive has an unexpected layout (no %s)", what,
                marker);
    }

    bld_rm_rf_root(prefix);
    argv[0] = (char *)"mv";
    argv[1] = src.p;
    argv[2] = (char *)prefix;
    argv[3] = NULL;
    ok = osr_run_root(argv) == 0;
    bld_rm_rf_root(str_text(&tmp));
    if (!ok) osr_die("failed to install %s into %s", what, prefix);
    str_freev(&tmp, &archive, &src, &probe, (Str *)NULL);
}
