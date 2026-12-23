/* lib/buildkit.h -- what the builder files share: the registry row, the group
 * tables lib/build.c searches, and on POSIX the toolkit the builders are
 * written against (lib/buildkit.c).
 *
 * Private to the build subsystem: only lib/build.c, lib/buildkit.c and
 * lib/build_*.c include it. A builder stays static in its group file and is
 * reached through that file's table; adding one touches nothing else.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_BUILDKIT_H
#define OSR_BUILDKIT_H

#include "build.h"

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

/* The group tables, one per lib/build_*.c, each ended by a row whose name is
 * NULL. A new group file adds its table here and in lib/build.c's list. */
extern const Builder bld_apps[]; /* release installers, both systems */
#ifdef _WIN32
extern const Builder bld_win[];
#else
extern const Builder bld_release[]; /* upstream releases, else source */
extern const Builder bld_vendor[];  /* vendor repos, scripts, LLVM */
extern const Builder bld_opt[];     /* vendor tarballs under /opt */
extern const Builder bld_source[];  /* the large source builds */
#endif

/* --- release versions and URLs (lib/build.c) --------------------------- */

/* bld_tag_newer -- `sort -V | tail -n 1` over two vN.N.N tags: is a the later
 * release? Dotted numeric compare, leading v ignored. */
int bld_tag_newer(const char *a, const char *b);

/* bld_version_plan -- say what replacing have ("" when nothing is installed)
 * with want means: 0 after osr_info_installed, 1 after
 * "installing <name> <want>" or "upgrading <name> <have> -> <want>". */
int bld_version_plan(const char *name, const char *have, const char *want);

/* bld_tag_bare -- the release tag without its leading `v`: the version as an
 * asset names it (fzf-0.74.3-...) where the tag is v0.74.3. Points into
 * tag. */
const char *bld_tag_bare(const Str *tag);

/* bld_gh_asset -- https://github.com/<repo>/releases/download/<tag>/<asset>.
 * The asset name is composed by the caller, because only the caller knows
 * whether its vendor spells the arch amd64, x86_64 or x64. */
void bld_gh_asset(Str *out, const char *repo, const Str *tag,
                  const char *asset);

#ifndef _WIN32

/* LOCAL_APPS_DIR -- where a builder's own .desktop entries go: XDG's default
 * data dirs include it, and no package manager writes there. */
#define LOCAL_APPS_DIR "/usr/local/share/applications"

/* Who a command runs as, which for the compiling builders is not always the
 * caller: a build runs as OSR_USER, its install as root (§8). */
typedef enum { AS_SELF, AS_ROOT, AS_USER } As;

/* --- small local plumbing --------------------------------------------- */

/* BLD_SRC_DIR -- where a checkout to build lives, under the riced user's home:
 * what is built there gets installed as root, and in a shared /tmp another
 * account could have put the tree there first. */
#define BLD_SRC_DIR "/.cache/os-rice/"

/* bld_make_tmp_dir -- `mktemp -d`: a new private directory under $TMPDIR, its
 * path into out; 0 when it cannot be made. The caller removes it. */
int bld_make_tmp_dir(Str *out);

/* bld_rm_rf -- `rm -rf <path>`, run rather than walked: cleanup must not be the
 * thing that fails, and rm already knows every corner case. */
void bld_rm_rf(const char *path);

/* bld_find_file -- `find <dir> -type f -name <name> | head -n 1`. */
int bld_find_file(Str *out, const char *dir, const char *name);

/* bld_find_file_depth -- the same with find's -maxdepth. */
int bld_find_file_depth(Str *out, const char *dir, const char *name, int depth);

/* bld_find_path -- `find <dir> -type f -path '*<suffix>' | head -n 1`. */
int bld_find_path(Str *out, const char *dir, const char *suffix);

/* bld_make_tmp_file -- `mktemp`: a new empty file under $TMPDIR, its path into
 * out; 0 when it cannot be made. The caller unlinks it. */
int bld_make_tmp_file(Str *out);

/* bld_refresh_desktop_db -- `update-desktop-database <dir>` as root when the
 * tool exists: the best-effort tail of every builder that writes a .desktop
 * entry. */
void bld_refresh_desktop_db(const char *dir);

/* bld_has_text -- `grep <needle>` over len bytes that are not
 * NUL-terminated. */
int bld_has_text(const char *hay, size_t len, const char *needle);

/* bld_unpack -- extract archive into dir through lib/archive.c (the system tar
 * or unzip, else the vendored decoders); 1 on success. */
int bld_unpack(const char *archive, const char *dir);

/* bld_unpack_root -- unpack as root, dropping strip leading path components,
 * for a destination under /opt or /usr: the extraction itself is privileged
 * rather than unpacked somewhere writable and copied. */
int bld_unpack_root(const char *archive, const char *dir, int strip);

/* bld_pkgconfig_env -- the `PKG_CONFIG_PATH=<value>` assignment for `env`, with
 * the system pkgconfig dirs appended. A pkg-config from Homebrew, conda or
 * nix shadows the system one and searches only its own prefix, so a source
 * build would miss system libs that are installed (wayland-client, gtk4). */
void bld_pkgconfig_env(Str *out);

/* bld_build_jobs -- `${OSR_BUILD_JOBS:-$(nproc 2>/dev/null || echo 2)}`. nproc
 * is run rather than replaced with sysconf(): it honours the cpu affinity mask
 * and sysconf does not. */
void bld_build_jobs(Str *out);

/* bld_jobs_flag -- the same number as one `-j<n>` argument. */
void bld_jobs_flag(Str *out);

/* bld_run_in_dir -- `( cd <dir> && [as_root|as_user] <argv> )`, its exit status
 * (127 when it cannot start). The fork only keeps the chdir out of this
 * process. */
int bld_run_in_dir(const char *dir, As as, char *const argv[]);

/* bld_pkg -- osr_pkg_install for a builder's own prerequisites (§1a), its
 * result ignored: the build that follows fails on what is missing. */
void bld_pkg(const char *const names[]);

/* bld_read_stamp -- the version a builder stamped into path, "" when there is
 * no stamp. */
void bld_read_stamp(Str *out, const char *path);

/* bld_link_bin -- `ln -sf <target> /usr/local/bin/<name>` as root. */
void bld_link_bin(const char *target, const char *name);

/* --- version probes ------------------------------------------------------
 * A builder that installs an upstream release compares the version on the box
 * with the newest release, so a rerun upgrades instead of skipping. */

/* bld_tool_version -- the version on the first line `<tool> <arg>` prints, 0
 * when there is no such tool or the line carries none. */
int bld_tool_version(Str *out, const char *tool, const char *arg);

/* bld_tool_version_2 -- MAJOR.MINOR of a tool on PATH, 0 when there is no such
 * tool or its first line carries no version. */
int bld_tool_version_2(Str *out, const char *tool);

/* bld_tool_at_least -- is `<tool> --version` at least MAJOR.MINOR want? */
int bld_tool_at_least(const char *tool, const char *want);

/* bld_release_plan -- bld_version_plan for the version `<tool> <arg>`
 * reports. */
int bld_release_plan(const char *name, const char *tool, const char *arg,
                     const char *want);

/* --- the shared primitives ------------------------------------------- */

/* bld_install_zip_bins -- the .zip counterpart of osr_install_tarball_bin, for
 * several binaries out of one archive (NULL-terminated bins). Warns and
 * returns 0 on failure rather than dying: its caller has a fallback route. */
int bld_install_zip_bins(const char *url, const char *const bins[]);

/* bld_install_local_pkg -- download the package at url as $TMPDIR/<file>, hand
 * it to dnf, pacman or else apt-get, which pull its deps, and remove it; what
 * names the program in errors. Dies on failure. */
int bld_install_local_pkg(const char *url, const char *file, const char *what);

/* bld_fetch_unpack -- download the archive at url and unpack it into a new
 * temporary directory, its path into dir. Dies on failure; the caller removes
 * the directory. */
void bld_fetch_unpack(Str *dir, const char *url);

/* bld_has_glibc -- is the glibc loader an upstream release binary asks for
 * here? Asked of glibc rather than of musl: a glibc box may carry musl's
 * loader too. */
int bld_has_glibc(void);

/* bld_tag_of -- the newest release tag of a repo, or a hard stop: a builder
 * with no version has nothing to download. */
void bld_tag_of(Str *out, const char *repo);

/* bld_arch -- $OSR_ARCH, the uname arch osr_detect exported ("x86_64"). */
const char *bld_arch(void);

/* bld_arch_deb -- $OSR_ARCH_DEB, the same in dpkg's spelling ("amd64"). */
const char *bld_arch_deb(void);

/* bld_newest_tag -- the newest of repo's latest 100 tags that start with want
 * ("v50.", "llvmorg-23.") and carry no prerelease suffix after it, into out;
 * 0 when none does. GitHub lists the newest first, so an old major drops off
 * the page only years after its last release. */
int bld_newest_tag(Str *out, const char *repo, const char *want);

/* bld_arch_map -- translate this machine's uname arch into what one vendor
 * calls it, from a NULL-terminated {uname, theirs, ...} table. An arch with no
 * entry ends the run HERE, named, rather than becoming a 404 later. */
const char *bld_arch_map(const char *const pairs[], const char *what);

/* bld_release_check -- the newest release tag of repo into tag, then
 * bld_release_plan against `<tool> --version`. 1 when there is a release to
 * install; 0 when the installed one is current, or when the lookup failed and
 * a copy is in place (kept, with a warning). Dies with neither. */
int bld_release_check(Str *tag, const char *repo, const char *name,
                      const char *tool);

/* --- staged /opt installs (lib/buildkit.c says why they stage there) -- */

/* bld_stage_dir -- a staging directory `<parent>/.<what>-XXXXXX` made as root
 * and handed to the invoking user, so the download and unpack run unprivileged;
 * its path into out, 0 when it cannot be made. */
int bld_stage_dir(Str *out, const char *parent, const char *what);

/* bld_rm_rf_root -- `rm -rf <path>` as root, for a staging dir under /opt whose
 * ownership went back to root, or a tree being replaced. */
void bld_rm_rf_root(const char *path);

/* bld_opt_install_tree -- download the archive at url (size bytes, 0 when
 * unknown) beside prefix, unpack it, and move its single top directory into
 * place as prefix. That directory must hold marker; what names the staging
 * directory and the app in errors. Dies on failure; the caller sets
 * ownership. */
void bld_opt_install_tree(const char *prefix, const char *url, long size,
                          const char *marker, const char *what);

#endif /* !_WIN32 */

#endif /* OSR_BUILDKIT_H */
