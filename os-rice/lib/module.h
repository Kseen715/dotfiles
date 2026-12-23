/* lib/module.h -- the API a module written in C calls, on either system.
 *
 * A module is one translation unit at modules/<name>.c, exporting
 * `int osrm_<name>(void)` and describing itself with OSR_MODULE, that installs
 * one thing: package, config, service. It is one file with one signature on
 * every system; where the systems differ, they differ inside lib/module.c,
 * which has a POSIX body and a Win32 body under this one contract.
 *
 * The runner calls a module after osr_detect and osr_resolve_user, so the
 * facts are already exported (OSR_PKG, OSR_DISTRO, OSR_USER, OSR_HOME,
 * OSR_THEME, ...). Read them through the accessors below, not getenv.
 *
 * Logging (osr_infof, osr_debugf, osr_warnf, osr_successf and osr_die, the
 * one fatal path) is declared in common.h, which this header includes.
 *
 * Return 1 for success, 0 for failure. A failing module is reported and the
 * run continues: one broken module must not abort a whole rice install.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_MODULE_H
#define OSR_MODULE_H

#include "common.h"

/* --- how a module describes itself -----------------------------------------
 * Under the includes of modules/<name>.c:
 *
 *   OSR_MODULE("mako", mako, OSR_POSIX, THEMABLE)
 *   OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
 *
 * OSR_MODULE is the name `osr module` takes, the function's suffix, the
 * systems it runs on (OSR_POSIX, OSR_WINDOWS, OSR_BOTH) and whether it reads
 * the resolved theme (THEMABLE, NOT_THEMABLE).
 *
 * Each OSR_NEED after it is one thing that module needs of the machine: a
 * fact, an operator, a value and what an unmet one means (lib/needs.h). It
 * must hold on every distro the module runs on; what one install route needs
 * is that builder's own check. A need of something only the other system has,
 * a glibc or a Windows build, does not apply here and is passed over.
 *
 *   OSR_NEED("module", "==", "osrvv", NEED_FAIL)
 *
 * runs the osrvv module first, once per run however many need it, and holds
 * only when that one's own needs do; with NEED_WARN this module still runs
 * when that one fails. nob.c refuses a name that is no module
 * and modules that need each other in a loop. rust and paru need no row: a
 * cargo: or aur: package brings them (osr_pkg_module).
 *
 * nob.c copies these rows, and OSR_RELEASE, out of every modules/ file, by the
 * macro's name at the start of a line, into build/modules.gen.h, from which
 * lib/modules.c, lib/needs.c and lib/build_apps.c make their tables. Here they
 * only declare the function. No semicolon: ISO C has no empty declaration.
 * ------------------------------------------------------------------------- */
#define OSR_MODULE(name, fn, systems, theme) int osrm_##fn(void);
#define OSR_NEED(fact, op, value, unmet)

/* OSR_RELEASE -- a GitHub release that installs the package app: its title,
 * its repository, a package to install first (a name for lib/pkgmap/, where it
 * may be empty), the asset for Linux and for Windows, and how the Linux one
 * installs (lib/build_apps.c):
 *
 *   RELEASE_PACKAGE  a native package where the manager is apt, dnf or
 *                    pacman, else a tarball of bin/ and share/. The installed
 *                    version is what `<app>-cli` or the manager says.
 *   RELEASE_SCRIPT   a tarball whose install.sh writes ~/.local
 *
 * In an asset's name {version} is the release, {arch} the machine (x86_64 or
 * aarch64; x64 or arm64 on Windows) and {pkg} the package's suffix, .tar.gz
 * for a tarball. The package needs no map row: a row overrides the release. */
#define OSR_RELEASE(app, title, repo, deps, posix_asset, win_asset, how)

/* OSR_PACKAGES -- the whole of a module that only installs packages: names is
 * one string of them, separated by spaces, installed in one step called
 * desc. */
#define OSR_PACKAGES(fn, desc, names) \
    int osrm_##fn(void) { return osr_pkg_install_words(desc, names); }

/* --- what the module was given --------------------------------------------
 * Each accessor returns a string borrowed from the environment, never NULL.
 * ------------------------------------------------------------------------- */

/* osr_mod_root -- the os-rice/ directory ($OSR_ROOT, else "."). */
const char *osr_mod_root(void);
/* osr_mod_dotfiles -- config/ in the dotfiles checkout ($OSR_DOTFILES, else
 * "../config"). */
const char *osr_mod_dotfiles(void);
/* osr_mod_user -- the account being riced (§8), "" when unknown. */
const char *osr_mod_user(void);
/* osr_mod_home -- that account's home directory. */
const char *osr_mod_home(void);
/* osr_mod_theme -- the resolved theme name, "" if none. */
const char *osr_mod_theme(void);
/* osr_mod_theme_dir -- themes/<name>, "" if none. */
const char *osr_mod_theme_dir(void);
/* osr_mod_pkg -- apt|dnf|pacman|apk|xbps|portage|termux, "windows" on
 * Windows. When nothing exported the facts (`osr module run`, a standalone
 * binary), the first call detects and exports them all. */
const char *osr_mod_pkg(void);
/* osr_mod_distro -- the os-release ID, "windows" on Windows. */
const char *osr_mod_distro(void);
/* osr_mod_init -- systemd | openrc | runit | sysvinit, "scm" on Windows. */
const char *osr_mod_init(void);

/* --- theme-only mode ------------------------------------------------------
 * §6a. `osr theme <name>` runs the same modules a rice install runs with every
 * mutating verb neutralized; what survives is the file copying, which is what
 * a theme is. The mutating entry points of lib/{pkg,build,fetch,git,service,
 * nerdfont}.c check this flag and become logging no-ops; lib/apply.c's verb
 * list (`osr apply verbs`) is the specification. Queries (pkgmap resolution,
 * "is this installed", a version probe) stay live: a module branches on them.
 * ------------------------------------------------------------------------- */

/* osr_theme_only -- 1 in a theme-only run (on POSIX also when
 * $OSR_THEME_ONLY is set). */
int osr_theme_only(void);
/* osr_set_theme_only -- turn theme-only mode on or off for this process. */
void osr_set_theme_only(int on);
/* osr_theme_only_skip -- log that verb is skipped and return 1: the body
 * every neutralized entry point shares. */
int osr_theme_only_skip(const char *verb);

/* --- running things -------------------------------------------------------
 * "As root" and "as OSR_USER" prepend sudo only when this process is not
 * already that identity. Termux and Windows have one identity, so there they
 * run the command as is.
 * ------------------------------------------------------------------------- */

/* osr_run_step -- run argv as a step: a live window (spinner, dimmed tail of
 * its output) collapsing to one [ok]/[!!] line, or streamed lines off a TTY
 * and under --verbose. A failure prints "<desc> failed" and exits: a module
 * must not go on after a half-applied mutation. Returns 1. */
int osr_run_step(const char *desc, char *const argv[]);

/* osr_step -- the same step around fn(ctx), a function of this program, run
 * in a forked child whose output the window captures (directly on Windows).
 * fn returns 1 for success; a failure is fatal, as in osr_run_step. */
int osr_step(const char *desc, int (*fn)(void *ctx), void *ctx);

/* osr_step_try -- osr_step that reports a failure and returns 0 instead of
 * ending the run: for an optional package only some distros carry. */
int osr_step_try(const char *desc, int (*fn)(void *ctx), void *ctx);

/* osr_pkg_install_step -- osr_pkg_install inside a step, fatal on failure:
 * the shape almost every module opens with. */
int osr_pkg_install_step(const char *desc, const char *const names[]);
/* osr_pkg_install_words -- the same for names in one string, separated by
 * spaces. */
int osr_pkg_install_words(const char *desc, const char *names);
/* osr_pkg_module -- the module that provides what a map row's right-hand side
 * installs through ("cargo:ouch" -> "rust"), NULL when it needs none. The
 * install steps above run it first on a box without. */
const char *osr_pkg_module(const char *spec);
/* osr_pkg_install_step_try -- the same, non-fatal: for a package the rice
 * would like but can live without. Returns 1 on success. */
int osr_pkg_install_step_try(const char *desc, const char *const names[]);

/* osr_run -- run argv now, output straight through. Returns its exit status,
 * 127 when it could not be started. */
int osr_run(char *const argv[]);
/* osr_run_root -- osr_run as root. In a theme-only run without a cached sudo
 * ticket the command is skipped and 0 returned: a hotkey has no terminal to
 * type a password into. */
int osr_run_root(char *const argv[]);
/* osr_run_user -- osr_run as OSR_USER. */
int osr_run_user(char *const argv[]);

/* osr_run_root_quiet -- osr_run_root with stdout and stderr discarded and no
 * theme-only check, for a best-effort probe or action whose output is noise.
 */
int osr_run_root_quiet(char *const argv[]);

/* osr_run_user_quiet -- osr_run_user with stdout and stderr discarded, for a
 * best-effort action whose failure the caller reports itself. */
int osr_run_user_quiet(char *const argv[]);

/* osr_run_in -- osr_run with stdin taken from in_fd. */
int osr_run_in(char *const argv[], int in_fd);

/* osr_run_user_in -- osr_run_user with stdin taken from in_fd: the receiving
 * half of a `<fetch> | sh -s -- ...` pipeline run as the riced account. */
int osr_run_user_in(char *const argv[], int in_fd);

/* osr_run_user_quiet_in -- the same with stdout on /dev/null (an append made
 * through `tee -a` must not echo what it wrote); stderr still shows. */
int osr_run_user_quiet_in(char *const argv[], int in_fd);

/* osr_run_root_in -- osr_run_root with stdin taken from in_fd and no
 * theme-only check: how an upstream installer script that must run as root
 * is fed. */
int osr_run_root_in(char *const argv[], int in_fd);

/* osr_run_root_quiet_in -- the same with stdout on /dev/null: a file written
 * through `tee <path>` as root must not echo what it wrote. */
int osr_run_root_quiet_in(char *const argv[], int in_fd);

/* osr_run_step_root -- osr_run_step around a command run as root. */
int osr_run_step_root(const char *desc, char *const argv[]);

/* osr_run_step_user -- osr_run_step around a command run as the riced
 * account (an AUR helper: makepkg refuses root). */
int osr_run_step_user(const char *desc, char *const argv[]);

/* osr_run_capture -- run argv and append its stdout to out (stderr
 * discarded), for the probes modules make (`id -nG`). Returns 1 when it
 * exited 0. */
int osr_run_capture(char *const argv[], Str *out);

/* osr_run_capture_err -- the same with stderr folded in, for a tool whose
 * report goes to stderr (wget --spider -S prints the headers there). */
int osr_run_capture_err(char *const argv[], Str *out);

/* osr_run_root_capture -- osr_run_capture_err as root: a privileged probe
 * whose diagnostics are the answer (xbps's conflict report). */
int osr_run_root_capture(char *const argv[], Str *out);

/* osr_run_user_capture -- osr_run_capture as the riced account, for a probe
 * whose answer depends on that account (git's view of a repo it owns). */
int osr_run_user_capture(char *const argv[], Str *out);

/* osr_free_mib -- the free space of the filesystem dir is on, in MiB; 0 when
 * it cannot be read. POSIX only. */
long osr_free_mib(const char *dir);

/* osr_have_cmd -- `command -v <name>`: 1 when name is on PATH. */
int osr_have_cmd(const char *name);

/* osr_setcap -- grant file capabilities (e.g. "cap_perfmon+ep") to the
 * installed program cmd, and on apt and pacman install the hook that
 * reapplies them after an upgrade replaces the file; elsewhere that loss is
 * warned about. Best-effort: cmd or setcap missing, or a filesystem without
 * xattrs, returns 0 and is not fatal. Always 0 on Windows. */
int osr_setcap(const char *caps, const char *cmd);

/* --- packages ------------------------------------------------------------- */

/* osr_pkg_install -- install the NULL-terminated logical names: resolve each
 * through lib/pkgmap/, skip what is installed, refresh the index once per
 * run, then one native install command. Provider rows (`script:`, `cargo:`,
 * `aur:`, `source:`) follow in a second pass, in manifest order, because the
 * native batch carries the downloaders and toolchains they need. */
int osr_pkg_install(const char *const names[]);
/* osr_pkg_installed -- is the logical name installed: the native database
 * for a native row, `pacman -Q` for aur:, the command on PATH for the other
 * providers. */
int osr_pkg_installed(const char *name);

/* osr_pkg_need -- install one logical name unless test_command (NULL: the
 * name itself) is already on PATH. For a dependency known by its command: a
 * builder that needs `cargo` asks for the package `rustup`. */
int osr_pkg_need(const char *name, const char *test_command);

#ifdef _WIN32
/* osr_pkg_needs_admin -- would installing these names prompt for elevation?
 * Asked once before any work, so the one elevation prompt of a run comes up
 * front. POSIX has no counterpart: sudo escalates per command. */
int osr_pkg_needs_admin(char **names, int count);

/* osr_scoop_prefix -- the directory scoop installed app into, set in out
 * (reset first). 0, out empty, when scoop is absent or app is not one of its
 * installs. */
int osr_scoop_prefix(const char *app, Str *out);
#endif

/* osr_pkg_native_installed -- the native package database's answer for a
 * real package name, with no pkgmap resolution. A builder uses it to report a
 * distro package that shadows the tree it installs (reported, never removed,
 * §5). */
int osr_pkg_native_installed(const char *pkg);
#ifndef _WIN32
/* osr_pkg_native_version -- the version of the installed package pkg into out,
 * the distro's revision included; empty when it is not installed. */
void osr_pkg_native_version(Str *out, const char *pkg);
/* osr_pkg_native_install -- osr_pkg_install for one real package name, with no
 * pkgmap resolution: what a builder calls once it has added the repository,
 * as the logical name may lead back to that builder. */
int osr_pkg_native_install(const char *pkg);
#endif

/* osr_pkg_cargo -- the cargo: provider on its own: install crate as OSR_USER
 * into ~/.cargo/bin (cargo-binstall where it exists, else a source build)
 * unless name is already there. A source: builder's fallback when no
 * prebuilt asset exists for the target. Returns 1 on success. */
int osr_pkg_cargo(const char *name, const char *crate);

/* osr_pkg_remove -- resolve, drop what is not installed, then one remove
 * command. Providers own their own removal, so a non-native row is warned
 * about and skipped. */
int osr_pkg_remove(const char *const names[]);
/* osr_pkg_remove_step -- osr_pkg_remove inside a step, fatal on failure. */
int osr_pkg_remove_step(const char *desc, const char *const names[]);

/* osr_pkg_share_refresh -- call once before a run's first step: from then on
 * one refresh counts for every step, though each runs in its own process. */
void osr_pkg_share_refresh(void);
/* osr_pkg_ask_upgrade -- on Arch and a terminal, ask whether this run may
 * upgrade the whole system before it installs ($OSR_SYSTEM_UPGRADE=1 or 0
 * answers in advance). Without a yes nothing is upgraded. */
void osr_pkg_ask_upgrade(void);
/* osr_pacman_has_list -- did pacman ever fetch the package list of repo (NULL:
 * of any)? $OSR_PACMAN_SYNC is where the lists are, for the unit tests. */
int osr_pacman_has_list(const char *repo);
/* osr_pkg_refresh -- bring the package index up to date, every call. Call it
 * after changing what the index covers (enabling a repository); the install
 * path already refreshes once per run on its own. */
void osr_pkg_refresh(void);
#ifndef _WIN32
/* osr_pkg_refresh_once -- osr_pkg_refresh unless this run already did it: right
 * before an install, because a fresh container has no package lists yet. */
void osr_pkg_refresh_once(void);
#endif

/* osr_pkg_nonfree -- make nonfree packages installable (Void's
 * void-repo-nonfree), announced with reason; OSR_NONFREE=0 declines it for
 * the run. Returns 1 when a nonfree package can now be installed (also where
 * the default repos carry them), 0 when declined or the repo could not be
 * enabled: then do not install that package. Idempotent. */
int osr_pkg_nonfree(const char *reason);

/* osr_pkg_aur_helper -- "paru", "yay", or "", resolved at call time because
 * paru is often built mid-run. For flags no `aur:` row can carry. */
const char *osr_pkg_aur_helper(void);
/* osr_pkgmap_resolve -- append the real package name(s) for a logical name
 * to out: lib/pkgmap/<manager>.map then any.map, facet-qualified keys first
 * (§1a). An unlisted name passes through unchanged. */
void osr_pkgmap_resolve(Str *out, const char *name);

/* osr_apt_prune_bootstrap_lists -- drop the bootstrap source lists os-rice
 * wrote for a repo whose vendor package has since written its own: apt 3.0
 * refuses two lists for one URI with different signed-by keys. */
void osr_apt_prune_bootstrap_lists(void);

/* osr_apt_repo_configured -- does an apt list beside this path already
 * describe the repository uri? Asked before a builder writes its own list, for
 * the same apt 3.0 reason. Always 0 where apt is not the manager. */
int osr_apt_repo_configured(const char *uri, const char *beside);

/* --- boot ----------------------------------------------------------------- */

/* osr_initramfs_regen -- rebuild the boot initramfs with the distro's
 * generator (dracut, mkinitcpio, update-initramfs), for a change read only
 * from there (early microcode, a modprobe blacklist). No generator is warned
 * about and returns 1; so does Windows. */
int osr_initramfs_regen(void);

/* --- services ------------------------------------------------------------- */

/* osr_service_enable -- enable and start a service under this box's init,
 * resolving the logical name through lib/servicemap/ first. */
int osr_service_enable(const char *name);

/* --- files ----------------------------------------------------------------
 * Unless the name or an as_root flag says root, these write as OSR_USER, so a
 * module run under sudo leaves no root-owned file in the user's home.
 * ------------------------------------------------------------------------- */

/* osr_install_file -- copy src over dst, creating its directory and backing
 * dst up to dst.bak once; skipped when the contents already match (§2). 0
 * when src is missing or the copy fails. */
int osr_install_file(const char *src, const char *dst);
/* osr_ensure_line -- append line and a newline to file unless the file
 * already holds it (POSIX: as a substring; Windows: as a whole line),
 * creating the directory. */
int osr_ensure_line(const char *file, const char *line);
/* osr_mkdir_p -- `mkdir -p <dir>`. Returns 1 when it exited 0. */
int osr_mkdir_p(const char *dir);

/* osr_chmod -- `chmod <mode> <path>`, as root when as_root. The mode is a
 * string, as chmod takes it. Returns 1 when chmod exited 0. */
int osr_chmod(const char *mode, const char *path, int as_root);
/* osr_mkdir_p_all -- osr_mkdir_p for the NULL-terminated dirs in one
 * `mkdir -p` command, so the command log shows one command. */
int osr_mkdir_p_all(const char *const dirs[]);

/* osr_mkdir_p_root -- `mkdir -p <dir>` as root. Returns 1 when it exited 0. */
int osr_mkdir_p_root(const char *dir);

/* osr_cp -- `cp -f <src> <dst>`, as root when as_root. Returns 1 when cp
 * exited 0. */
int osr_cp(const char *src, const char *dst, int as_root);

/* osr_backup_once -- copy path to path.bak unless path is absent or the .bak
 * already exists: the .bak is what the machine had before os-rice, so a
 * rerun must not replace it. Returns 0 only when a needed copy failed. */
int osr_backup_once(const char *path, int as_root);

/* osr_write_root -- write text verbatim (include the trailing newline) to a
 * file os-rice owns at a path only root can write: a .desktop entry, an apt
 * source list. Rewrites every run; a file the machine owns wants
 * osr_seed_file_root. Returns 1 on success. */
int osr_write_root(const char *path, const char *text);
/* osr_append_root -- append text verbatim to path as root. */
int osr_append_root(const char *path, const char *text);

/* osr_write_user -- osr_write_root as OSR_USER, for a file os-rice owns under
 * that account's $HOME. Pick by who should own the result, not by who is
 * running. */
int osr_write_user(const char *path, const char *text);
/* osr_append_user -- append text verbatim to path as OSR_USER. */
int osr_append_user(const char *path, const char *text);

/* osr_install_layer -- osr_install_file for one owned config layer. */
int osr_install_layer(const char *src, const char *dst);

/* osr_rm_rf_user -- `rm -rf <path>` as the riced account, for a tree that
 * account owns; 1 when it exited 0. */
int osr_rm_rf_user(const char *path);

/* osr_chown_r -- `chown -R <owner> <dir>` as root, quietly; a NULL owner is
 * the riced account with its login group (`user:`). 1 when it exited 0; a
 * no-op that returns 1 on Windows. */
int osr_chown_r(const char *owner, const char *dir);

/* osr_run_sh_user -- osr_run_step_user around `sh -c <script>`. */
int osr_run_sh_user(const char *desc, const char *script);

/* osr_install_dotfile -- osr_install_layer from <dotfiles>/<src> to
 * <home>/<dst>, both relative. A dotfiles tree without that file is not an
 * error: it returns 1 and installs nothing. */
int osr_install_dotfile(const char *src, const char *dst);

/* osr_install_theme_file -- a file the theme ships as is, from
 * <theme dir>/config/<rel> to <home>/.config/<rel>, never rendered. Nothing
 * to install (no theme, or no such file) returns 1. */
int osr_install_theme_file(const char *rel);

/* osr_seed_file -- write content verbatim to dst as OSR_USER only when dst is
 * absent, creating its directory: §5's "seeded, then yours", for a file
 * os-rice must not own. An existing dst is success and is never rewritten. */
int osr_seed_file(const char *dst, const char *content);
/* osr_seed_file_root -- the same as root, for a path outside the home (/etc,
 * /usr/share). Pick by who should own the result: a root-owned dotfile is one
 * the user's session cannot rewrite. */
int osr_seed_file_root(const char *dst, const char *content);

/* osr_install_theme_layer -- install the current theme's <app>/<name> to dst,
 * shipped by the theme or rendered from the dotfiles template. Returns 0
 * when the theme has neither: the caller's cue to install the default. */
int osr_install_theme_layer(const char *app, const char *name, const char *dst);

#ifdef OSR_RUNTIME_MODULES
/* osr_module_runtime_run -- compile modules/<name>.c into the user cache when
 * stale, load it into this process, and call its osrm_<name>. Only in the
 * runtime-module build; static builds dispatch directly. */
int osr_module_runtime_run(const char *name);
/* osr_module_runtime_load -- all of that but the running: does the module
 * compile, and does this host have everything it calls? */
int osr_module_runtime_load(const char *name);
#endif

#endif /* OSR_MODULE_H */
