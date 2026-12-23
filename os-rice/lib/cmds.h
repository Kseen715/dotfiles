/* lib/cmds.h -- the harness's commands, on either system.
 *
 * One binary per host (build/osr, build/osr.exe) holds all of them: osr.c
 * dispatches on argv[1] and each command lives in its own translation unit.
 * Every osr_<cmd>_main takes the argument vector from the command word on
 * (argv[0] is "<cmd>", argv[1] its first argument) and returns the exit
 * status, as a rule 2 on bad usage. Beside them are the in-process forms a
 * caller inside this binary uses instead of running `osr <cmd>`.
 *
 * A few commands exist on one system only, and they are guarded here rather
 * than stubbed, so that `osr <name>` on a system without them is an unknown
 * command instead of one that runs and does nothing. osr.c's table is guarded
 * to match.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_CMDS_H
#define OSR_CMDS_H

/* osr_ui_main -- `osr ui <verb>`: the live step window, the palette as shell
 * assignments, the step counter. */
int osr_ui_main(int argc, char **argv);

/* osr_log_main -- `osr log <level> <message>`: one tagged line on stdout
 * (info, success, step) or stderr (warn, error, and debug when $OSR_DEBUG
 * is set). Exit 1 for error. */
int osr_log_main(int argc, char **argv);

/* osr_log_step -- print msg as an [INFO] line behind the "[03/12] " step
 * counter (OSR_STEP_N/OSR_STEP_TOTAL), none when the total is unknown, for a
 * caller in this process (the runner, per module). */
void osr_log_step(const char *msg);

/* osr_step_prefix -- the step counter alone, "[03/12] ", written into buf and
 * returned; "" when no total is known or buf is too small (32 bytes is
 * enough). For a caller composing its own line. */
const char *osr_step_prefix(char *buf, size_t buf_sz);

/* osr_state_main -- `osr state <verb>`: file, get, set, compose, installed
 * and installed add over ~/.config/osr/state.yaml. Exit 1 when a write
 * failed. */
int osr_state_main(int argc, char **argv);

/* osr_state_get -- the value of key in the state file, into out (its old
 * contents dropped) without a trailing newline; empty when unset or when
 * there is no state file. */
void osr_state_get(Str *out, const char *key);

/* osr_state_set -- write key: value to the state file as the riced account
 * (§8), keeping the other keys and the module list; 1 when written. */
int osr_state_set(const char *key, const char *value);

/* osr_installed_add -- record name as installed on this machine, in the
 * `modules` half of ~/.config/osr/state.yaml; idempotent. The rice manifest
 * says what a rice ships; this is what a theme apply has to repaint. 1 when
 * recorded or already there, 0 when the write failed. */
int osr_installed_add(const char *name);

/* osr_installed_get -- append the recorded module names to out, one per
 * line, in the order first recorded; nothing when there is no state file. */
void osr_installed_get(Str *out);

/* osr_user_main -- `osr user <verb>`: the target account, its login shell,
 * and the config-file primitives. */
int osr_user_main(int argc, char **argv);

/* osr_user_shell_is -- 1 when user already logs in with shell, canonical
 * paths compared. */
int osr_user_shell_is(const char *user, const char *shell);

/* osr_register_shell -- list shell in /etc/shells, as root, unless it is
 * there (§2): chsh refuses an unlisted shell. 1 when it is listed. */
int osr_register_shell(const char *shell);

/* osr_set_login_shell -- make shell the login shell of user by chsh, usermod
 * or a direct /etc/passwd rewrite, each verified, as root. 1 only when the
 * account really ends up with it: 0 is the caller's cue to warn. */
int osr_set_login_shell(const char *user, const char *shell);

/* osr_resolve_user -- export OSR_USER and OSR_HOME, the account being riced
 * and its home, for the runner and every child it forks. Order:
 * explicit_user > $SUDO_USER > $USER > whoever we are (§8). */
void osr_resolve_user(const char *explicit_user);

/* osr_theme_main -- `osr theme <verb>`: theme discovery, the manifest, the
 * palette and the picker. */
int osr_theme_main(int argc, char **argv);

/* osr_theme_meta -- append the theme's single-valued `key: value` field to
 * out; nothing when the theme does not define it. */
void osr_theme_meta(Str *out, const char *theme, const char *key);

/* osr_theme_exists -- 1 when name is a theme: themes/<name>/theme.list. */
int osr_theme_exists(const char *name);

/* osr_theme_list -- append every theme name to out, one per line. */
void osr_theme_list(Str *out);

/* osr_theme_menu -- append the theme picked in the numbered picker to out.
 * Prompt and input use /dev/tty, never stdout, which a `$(...)` captures;
 * empty, invalid or EOF input picks the default theme. */
void osr_theme_menu(Str *out);

/* osr_theme_configs -- append the config/ dirs the theme drops into
 * ~/.config (every `config:` line of its manifest) to out, one per line. */
void osr_theme_configs(Str *out, const char *name);

/* osr_rice_default_theme -- append the rice's `theme:` line, the theme
 * installed with it, to out; nothing when its manifest names none. */
void osr_rice_default_theme(Str *out, const char *rice);

/* osr_resolve_theme -- export OSR_THEME and OSR_THEME_DIR, inherited by
 * every child this process forks. Order: want > the picker on /dev/tty >
 * $OSR_DEFAULT_THEME when there is no terminal. Fatal on a want that is not
 * a theme: the user typed it, and guessing paints the wrong desktop. */
void osr_resolve_theme(const char *want);

/* osr_unset_theme -- export an empty OSR_THEME_DIR, which makes every theme
 * guard decline: for a run whose modules read no theme, so nobody is asked
 * for one. */
void osr_unset_theme(void);

/* osr_apply_theme_configs -- copy the config/ dirs the current theme
 * declares into ~/.config: the appearance dirs no module owns. 1 when every
 * one was copied, or there is no theme. */
int osr_apply_theme_configs(void);

/* osr_theme_read_lines -- append a manifest's directive lines to out, one per
 * line; the final line is dropped when the file ends without a newline, as a
 * `while read` loop would drop it. */
void osr_theme_read_lines(Str *out, const char *path);

/* osr_detect_main -- `osr detect <what>`: the distro and hardware facts, as
 * shell assignments. */
int osr_detect_main(int argc, char **argv);

/* osr_detect_export -- osr_detect straight into this process's environment,
 * inherited by every child it forks. what is "all" or one probe's name
 * ("ram", the one the runner re-runs after warming a sudo ticket). */
void osr_detect_export(const char *what);

/* osr_gpu_chip -- append the chip codename of the first GPU of vendor, out of
 * the exported OSR_GPU_DEVICES, to out. 0 when this box has no such GPU,
 * which differs from one whose codename lspci could not name. */
int osr_gpu_chip(Str *out, const char *vendor);

/* osr_install_main -- `osr install <verb>`: install.sh's help text,
 * listings, option loop and manifest parser, and the installer run itself. */
int osr_install_main(int argc, char **argv);

/* osr_module_main -- `osr module <verb>`: list, query and run the modules. */
int osr_module_main(int argc, char **argv);

/* osr_pkg_main -- `osr pkg <verb>`: resolve, install, remove and probe
 * packages through lib/pkgmap. */
int osr_pkg_main(int argc, char **argv);

#ifdef _WIN32
/* osr_reg_read_str -- one REG_SZ registry value into out, 1 when it was
 * there and non-empty. root is an HKEY, passed as void * so a caller need not
 * include windows.h to name one. */
int osr_reg_read_str(void *root, const char *subkey, const char *value,
                     char *out, unsigned long out_sz);
#endif

/* osr_net_main -- `osr net <verb>`: download a URL, follow its redirects,
 * look up a GitHub release tag. */
int osr_net_main(int argc, char **argv);

/* osr_build_main -- `osr build <verb>`: list, query and run the source
 * builders. */
int osr_build_main(int argc, char **argv);

/* osr_config_main -- `osr config <verb>`: seeded files, owned blocks and
 * composed config files. */
int osr_config_main(int argc, char **argv);

/* osr_git_main -- `osr git repo|plugin|omz`: clone or update a repo, an
 * oh-my-zsh custom plugin, oh-my-zsh itself. A failure is fatal. */
int osr_git_main(int argc, char **argv);

/* osr_service_main -- `osr service resolve|enable|disable <name>`: this
 * init's name for a service, or enable or disable it on whatever init this
 * box runs. */
int osr_service_main(int argc, char **argv);

/* osr_preflight_main -- `osr preflight <predicate>...`: a rice's
 * preconditions, checked before anything changes; fatal on the first unmet
 * one. `osr preflight check <predicate>` exits 0 when it holds. */
int osr_preflight_main(int argc, char **argv);

/* osr_fonts_main -- `osr fonts nerd [family]` on POSIX, `osr fonts install
 * [name]` or `installed <name>` on Windows: install a Nerd Font, or ask
 * whether one is registered. */
int osr_fonts_main(int argc, char **argv);

/* osr_migrate_main -- `osr migrate <verb>`: append to, replace a region of,
 * or warn about a seeded layer the user now owns (lib/migrate.h). */
int osr_migrate_main(int argc, char **argv);

/* osr_apply_main -- `osr apply verbs|modules [rice]|theme [name]`: the verbs
 * a theme apply neutralizes, the modules that carry a theme layer, or a
 * theme applied alone (§6a) and the session reloaded. */
int osr_apply_main(int argc, char **argv);

/* osr_reload_main -- `osr reload [all|x11|wayland|notify|gtk]`: tell the
 * running desktop to re-read its config. On Windows it only says to sign
 * out. */
int osr_reload_main(int argc, char **argv);

#ifndef _WIN32
/* POSIX only, each for a reason of its own: none has a Windows analogue
 * that would answer the same question, and an entry point that returned
 * "not here" would list a command that can never do anything. */

/* osr_gnome_main -- `osr gnome is-session|free-binding|keybind`: probe for a
 * GNOME session, free a key chord, register a custom shortcut. POSIX only:
 * gsettings. */
int osr_gnome_main(int argc, char **argv);

/* osr_benchmark_main -- `osr benchmark cpu [options]` measures throughput,
 * power and thermals, `sensors` lists their sources. Exit 3 is a missing
 * tool, which the launcher installs. POSIX only: MSRs, hwmon, cpufreq. */
int osr_benchmark_main(int argc, char **argv);

/* osr_undervolt_main -- `osr undervolt cpu <verb>`: CPU voltage offsets.
 * Only probe works yet (exit 0 when something is tunable); the other verbs
 * refuse. POSIX only: MSR and sysfs writes. */
int osr_undervolt_main(int argc, char **argv);

/* osr_testrun_main -- `osr test-run <test-dir>`: lint, then the C unit
 * tests. POSIX only: the suite drives the built binary under sh. */
int osr_testrun_main(int argc, char **argv);
#endif

/* osr_module_names -- append every module's name to out, one per line. */
void osr_module_names(Str *out);

/* osr_module_themable -- 1 when the module consumes the resolved theme,
 * which decides whether the runner has any reason to ask for one. */
int osr_module_themable(const char *name);

/* osr_module_has -- 1 when a module of that name exists. */
int osr_module_has(const char *name);

/* OSR_POSIX, OSR_WINDOWS, OSR_BOTH -- the systems a module is for, as its
 * OSR_MODULE row says. */
enum { OSR_POSIX = 1, OSR_WINDOWS = 2, OSR_BOTH = 3 };

/* osr_module_systems -- which of them the module called name is for; 0 when
 * there is none. */
int osr_module_systems(const char *name);

/* osr_module_packages -- the packages modules/<name>.c names, read out of its
 * source, into the lines of names; the one its OSR_RELEASE row wants first
 * into deps. Returns 0 when it also installs one whose name is not written
 * there, -1 when there is no source to read. */
int osr_module_packages(Str *names, Str *deps, const char *name);

/* osr_module_check -- `osr module check`: print what each package of module and
 * of the modules it needs is called on every distro. Returns 1 when one is not
 * there. Overwrites the detected distro, so nothing may follow it. */
int osr_module_check(const char *module);

/* osr_module_run -- run a module in this process; 1 on success, 0 when it
 * failed, -1 when this machine lacks something it needs and nothing was done.
 * The caller decides whether either ends the run. theme_only is the §6a pass:
 * every mutating verb becomes a no-op for the rest of this process, and a
 * module with no theme layer is skipped. A real run of a themable module is
 * recorded with osr_installed_add. */
int osr_module_run(const char *name, int theme_only);

/* osr_wallpaper_main -- `osr wallpaper [--list|--next|<path>]`, the command
 * behind wallpaper.sh: set or query the current theme's wallpaper. */
int osr_wallpaper_main(int argc, char **argv);

#ifndef _WIN32
/* osr_update_main -- `osr update [--src]`: replace this binary with the
 * release artifact for this OS, arch and libc, or a rebuild from the sources
 * (which a checkout must use). POSIX only: osr.ps1 has its own. */
int osr_update_main(int argc, char **argv);
#endif

#endif /* OSR_CMDS_H */
