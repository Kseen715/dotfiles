/* lib/build.h -- the `source:` provider builders, and the toolkit they are
 * written against.
 *
 * A builder installs one program a native package cannot provide on some
 * target (DESIGN §4), and is named by a pkgmap row (`lsd@jammy =
 * source:provide_lsd_deb`), which lib/pkg.c looks up in one registry on both
 * systems; each builder is compiled for the system it has a recipe for.
 *
 * A builder returns 1 for success. A POSIX builder that fails calls osr_die:
 * a half-installed program is not something to limp on from.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_BUILD_H
#define OSR_BUILD_H

#include "common.h"

/* osr_build_has -- is there a builder of this name in this build? */
int osr_build_has(const char *fn);

/* osr_build_run -- run the builder named fn and return its result; 0 for an
 * unknown name. A theme-only run skips it. */
int osr_build_run(const char *fn);

/* osr_build_upgrades -- does this builder compare the installed version with
 * the newest release itself? Then a caller enters it even when the program is
 * already on PATH, and the builder skips, installs or upgrades. 0 for an
 * unknown name. */
int osr_build_upgrades(const char *fn);

/* osr_build_needs_admin -- does this builder's recipe end in a system-wide
 * installer? Declared per entry in the registry, since only the builder
 * knows; lib/pkg.c asks before any work starts, so the one privilege prompt
 * comes up front rather than halfway through a compile. 0 for an unknown
 * name. */
int osr_build_needs_admin(const char *fn);

/* --- the artifact helpers --------------------------------------------------
 *
 * Which release asset to take, what kind of file it is, how to read a spec.
 * Pure string work with no I/O, so the rules that decide WHICH file gets
 * downloaded and WHAT it is can be asserted without a network, on any host.
 * ------------------------------------------------------------------------ */

/* osr_glob_match -- does text match pattern, a glob with `*` only, anchored
 * at both ends? Case-sensitive. */
int osr_glob_match(const char *pattern, const char *text);

/* osr_pick_release_asset -- scan a GitHub releases JSON payload for the first
 * "browser_download_url" whose filename matches `pattern` (never the whole
 * URL, so the host or path cannot satisfy it). Returns 1 and fills `out` on a
 * match, else 0 with `out` empty; a URL that does not fit `out` is skipped. */
int osr_pick_release_asset(const char *json, const char *pattern, char *out,
                           unsigned long out_sz);

/* What a downloaded artifact is. */
typedef enum {
    OSR_ARTIFACT_AUTO = 0, /* infer from the filename extension */
    OSR_ARTIFACT_ZIP,      /* portable archive: unpack, put its dir on PATH */
    OSR_ARTIFACT_EXE,  /* the program itself: place it, put its dir on PATH */
    OSR_ARTIFACT_MSI,  /* Windows Installer package: msiexec /qn (admin) */
    OSR_ARTIFACT_SETUP /* an installer .exe: run with silent switches (admin) */
} osr_artifact_kind;

/* osr_artifact_kind_of_file -- the kind implied by a filename's extension, or
 * AUTO when the extension says nothing useful. A bare .exe is taken to be the
 * program rather than an installer: that is what vendors publish beside their
 * archives, and a builder that means otherwise says so explicitly. */
osr_artifact_kind osr_artifact_kind_of_file(const char *filename);

/* osr_parse_artifact_spec -- split an artifact spec into kind (AUTO when it
 * names none), installer arguments (SETUP only, space-separated) and the
 * source that remains. 0 for an empty source or one that does not fit. See
 * osr_install_artifact for the grammar. */
int osr_parse_artifact_spec(const char *spec, osr_artifact_kind *kind,
                            char *args, unsigned long args_sz, char *source,
                            unsigned long source_sz);

/* --- the POSIX toolkit ------------------------------------------------ */
#ifndef _WIN32

/* osr_install_tarball_bin -- fetch a release tarball, find the named binary
 * anywhere inside it and install it 0755 into /usr/local/bin; 1 when the
 * install ran clean. Dies when the download, unpack or search fails.
 * dpkg-free, so it works where a zstd .deb cannot (bullseye's dpkg). */
int osr_install_tarball_bin(const char *url, const char *bin);

/* --- version guards a module makes before calling a builder ---------------
 *
 * Presence is not sufficiency: an old distro chafa or fzf passes
 * osr_pkg_install's "is it installed" probe and would never be replaced,
 * while the feature the rice needs is missing. A module asks first, which
 * costs one `--version` run. The MIN strings are exported for the step text
 * the modules print. */
#define OSR_CHAFA_MIN "1.16"
#define OSR_FZF_MIN   "0.66"

/* osr_chafa_ok -- is the chafa on PATH at least OSR_CHAFA_MIN? yazi runs
 * `chafa --probe off`, and an older chafa exits on the option, leaving the
 * preview blank. 0 when there is no chafa. */
int osr_chafa_ok(void);

/* osr_fzf_ok -- is the fzf on PATH at least OSR_FZF_MIN? zsh's up-arrow
 * history picker draws with --gutter, and an older fzf exits on it. 0 when
 * there is no fzf. */
int osr_fzf_ok(void);

/* OSR_LLVM_MAJOR -- the LLVM major modules/clang-23.c installs and the
 * clang-format major test/lint.sh formats with: other majors lay out some
 * constructs differently. */
#define OSR_LLVM_MAJOR "23"
/* osr_clang_format_ok -- is the clang-format on PATH at least
 * OSR_LLVM_MAJOR? */
int osr_clang_format_ok(void);
/* osr_llvm_ok -- are clang and clang-format on PATH both at least
 * OSR_LLVM_MAJOR? */
int osr_llvm_ok(void);
/* osr_llvm_prefix -- where LLVM's own release is installed:
 * $OSR_LLVM_PREFIX, else /opt/llvm-<OSR_LLVM_MAJOR>. */
const char *osr_llvm_prefix(void);
/* osr_llvm_release_installed -- did os-rice install LLVM's own release there?
 * Then a rerun goes to the builder, which upgrades it within the major, even
 * though the tools on PATH already meet it. */
int osr_llvm_release_installed(void);

/* osr_lsd_ok -- does the lsd on PATH run at all? A distro lsd links libgit2
 * and libssh2, and when one goes missing it stops at the dynamic loader
 * while `command -v` still finds it, and every aliased `ls` fails. The loader
 * error goes to stderr, so a broken lsd answers 0, like an absent one. */
int osr_lsd_ok(void);

/* osr_thunderbird_prefix -- the official build's installation directory:
 * $OSR_THUNDERBIRD_PREFIX, else /opt/thunderbird. */
const char *osr_thunderbird_prefix(void);

/* osr_build_zig -- install Zig from ziglang.org as a whole tree under
 * /usr/local/zig-<version>, symlinked into /usr/local/bin. want pins an exact
 * version ("0.14.1"); "" or NULL takes the newest stable. Exposed for the
 * ghostty source build, which asks for the version ghostty pins. Returns 1;
 * dies on failure. */
int osr_build_zig(const char *want);

#else /* _WIN32 */

/* --- the Windows toolkit --------------------------------------------------
 *
 * Everything here writes under %LOCALAPPDATA%\osr and changes PATH in HKCU,
 * so a builder needs no elevation unless it runs a system-wide installer.
 * None of it is reached from a map row: these are the parts a builder is
 * assembled from, and adding one never changes how a package resolves.
 * ------------------------------------------------------------------------ */

/* osr_bin_dir -- %LOCALAPPDATA%\osr\bin\<name> into out, where installed
 * executables live; 1 on success. */
int osr_bin_dir(const char *name, char *out, unsigned long out_sz);

/* osr_src_dir -- %LOCALAPPDATA%\osr\src\<name> into out, where a builder
 * clones and compiles; 1 on success. */
int osr_src_dir(const char *name, char *out, unsigned long out_sz);

/* osr_artifact_url -- turn a source into a downloadable URL in url_out; 1 on
 * success, 0 (with a warning for a failed lookup) otherwise:
 *
 *   https://host/path/file.zip     used as-is
 *   gh:<owner>/<repo>:<pattern>    newest GitHub release of <owner>/<repo>,
 *                                  first asset whose filename matches
 *                                  <pattern>, for version-named assets
 */
int osr_artifact_url(const char *source, char *url_out, unsigned long url_sz);

/* osr_fetch_artifact -- download `url` into the temp directory, writing the
 * resulting path to `path_out`. Returns 1 on success; warns on failure. */
int osr_fetch_artifact(const char *url, char *path_out, unsigned long path_sz);

/* osr_unzip -- expand `archive` into `dest_dir` (created if needed); 1 on
 * success. Uses Expand-Archive, falling back to Shell.Application on hosts
 * too old for it, and to the vendored reader in lib/archive.c on a host with
 * neither. */
int osr_unzip(const char *archive, const char *dest_dir);

/* osr_find_exe_dir -- search `root` up to `depth` levels down for
 * `exe_name` (case-insensitive) and put the directory holding it in `out`; 1
 * when found. Release archives disagree about wrapping their contents in a
 * version-named folder, so the layout cannot be assumed. */
int osr_find_exe_dir(const char *root, const char *exe_name, int depth,
                     char *out, unsigned long out_sz);

/* osr_place_binary -- copy `src_file` to `dest_dir\<exe_name>`, creating the
 * directory. Returns 1 on success; warns on failure. */
int osr_place_binary(const char *src_file, const char *dest_dir,
                     const char *exe_name);

/* osr_add_to_path -- append `dir` to the user's PATH (HKCU) if it is not
 * already there, tell running shells, and add it to this process so a
 * just-installed command resolves without a new shell. */
void osr_add_to_path(const char *dir);

/* osr_run_user_installer -- hand `file` to a vendor installer with `args`:
 * msiexec for MSI, the file itself for SETUP. For one that installs for this
 * account only, so nothing is elevated. 1 when it exits 0. */
int osr_run_user_installer(osr_artifact_kind kind, const char *file,
                           const char *args, const char *name);

/* osr_run_installer -- osr_run_user_installer for an installer that writes
 * outside the user's tree, so it elevates first (one prompt per run, see
 * elevate.h) and returns 0 if that is declined. */
int osr_run_installer(osr_artifact_kind kind, const char *file,
                      const char *args, const char *name);

/* osr_run_install_script -- fetch `url` and run it through PowerShell
 * (`irm | iex`), for a map's `script:` provider; name labels the step. No
 * elevation is requested: a script that needs admin belongs behind a source:
 * builder that declares it. Returns 1 when the script exits 0. */
int osr_run_install_script(const char *url, const char *name);

/* osr_install_artifact -- fetch one artifact and install it, the body a
 * simple builder would otherwise repeat. `spec` is `[<kind>:]<source>`, where
 * <source> is as osr_artifact_url accepts and <kind> is inferred from the file
 * extension unless written (SETUP carries its silent switches comma-separated
 * after the kind: `setup,/S:<url>`).
 *
 * ZIP and EXE land under %LOCALAPPDATA%\osr\bin\<name> and go on PATH; MSI
 * and SETUP are handed to the vendor's installer. Returns 1 when
 * `test_command` resolves afterwards (or an installer succeeded); warns and
 * returns 0 otherwise. */
int osr_install_artifact(const char *spec, const char *name,
                         const char *test_command);

/* OSR_CMD_MAX -- how long a command line a builder composes. Paths are
 * OSR_PATH_MAX (lib/common.h); a command line holds two of them plus flags. */
#define OSR_CMD_MAX 2048

#endif /* _WIN32 */

#endif /* OSR_BUILD_H */
