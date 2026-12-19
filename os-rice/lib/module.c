/* lib/module.c -- lib/module.h, with a POSIX body and a Win32 body.
 *
 * The two systems run a step, escalate and write a file differently enough
 * that each body is written out whole rather than threaded with #ifdefs line
 * by line; the functions that read the same on both close the file. Read the
 * POSIX body for the design: the Windows body's comment lists where the two
 * diverge. Packages are lib/pkg.c's, with their providers.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32

#define _XOPEN_SOURCE 700

#include "common.h"
#include "module.h"
#include "cmds.h"
#include "ui.h"
#include "render.h"

#include <fcntl.h>
#include <pwd.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* --- the facts ------------------------------------------------------------ */

const char *osr_mod_root(void) { return env_str("OSR_ROOT", "."); }
const char *osr_mod_dotfiles(void) {
    return env_str("OSR_DOTFILES", "../config");
}
const char *osr_mod_user(void) { return env_str("OSR_USER", ""); }
const char *osr_mod_home(void) {
    return env_str("OSR_HOME", env_str("HOME", ""));
}
const char *osr_mod_theme(void) { return env_str("OSR_THEME", ""); }
const char *osr_mod_theme_dir(void) { return env_str("OSR_THEME_DIR", ""); }
const char *osr_mod_pkg(void) {
    /* Probed once, so a box with no recognised manager does not re-probe and
     * warn on every call. "all", not one facet: the pkgmaps key off the
     * release and arch facets too. */
    static int probed = 0;
    if (!probed && env_str("OSR_PKG", "")[0] == '\0') {
        probed = 1;
        osr_detect_export("all");
    }
    return env_str("OSR_PKG", "");
}
const char *osr_mod_distro(void) { return env_str("OSR_DISTRO", ""); }
const char *osr_mod_init(void) { return env_str("OSR_INIT", ""); }

/* --- running things ------------------------------------------------------- */

/* whoami -- the account this process runs as, "" when unknown. */
static const char *whoami(void) {
    struct passwd *pw = getpwuid(getuid());
    return (pw != NULL && pw->pw_name != NULL) ? pw->pw_name : "";
}

/* escalate -- argv with sudo (want_user NULL: root) or `sudo -u want_user`
 * prepended, only when this process is not already that identity. Returns a
 * malloc'd NULL-terminated vector of borrowed strings: free the vector only. */
static char **escalate(char *const argv[], const char *want_user) {
    size_t n = 0;
    size_t i;
    char **out;
    int need;
    size_t prefix;

    while (argv[n] != NULL) n++;
    if (want_user == NULL) {
        need = getuid() != 0;
        prefix = need ? 1 : 0;
    } else {
        need = *want_user != '\0' && strcmp(whoami(), want_user) != 0;
        prefix = need ? 3 : 0;
    }
    /* Termux has one uid, never 0, and no sudo: everything os-rice touches
     * there ($PREFIX and $HOME) is already ours. */
    if (osr_on_termux()) {
        need = 0;
        prefix = 0;
    }

    out = (char **)malloc((n + prefix + 1) * sizeof(char *));
    if (out == NULL) osr_die_oom();
    if (need) {
        out[0] = (char *)"sudo";
        if (want_user != NULL) {
            out[1] = (char *)"-u";
            out[2] = (char *)want_user;
        }
    }
    for (i = 0; i < n; i++) out[prefix + i] = argv[i];
    out[prefix + n] = NULL;
    return out;
}

/* spawn_io -- fork and exec argv, wait, and return its exit status (127 when
 * it could not be started). in_fd, out_fd and err_fd, when not -1, replace the
 * child's stdin, stdout and stderr. */
static int spawn_io(char *const argv[], int in_fd, int out_fd, int err_fd) {
    pid_t pid;
    int rc;
    /* Under the board, output nobody captured goes to the run log: written to
     * the terminal it would land inside the block being repainted. Its prompt
     * would go there too, so stdin is /dev/null, as for a captured step
     * (detach_stdin): a command that asks fails at once rather than waiting
     * on a question nobody can see. sudo asks on /dev/tty, not here. */
    int log_fd = out_fd < 0 || err_fd < 0 ? osr_board_log_fd() : -1;
    int null_in = -1;

    osr_log_argv(argv);
    if (log_fd >= 0) {
        if (out_fd < 0) out_fd = log_fd;
        if (err_fd < 0) err_fd = log_fd;
        if (in_fd < 0) in_fd = null_in = open("/dev/null", O_RDONLY);
    }
    pid = osr_fork();
    if (pid < 0) {
        if (log_fd >= 0) close(log_fd);
        if (null_in >= 0) close(null_in);
        return 127;
    }
    if (pid == 0) {
        if (in_fd >= 0) dup2(in_fd, 0);
        if (out_fd >= 0) dup2(out_fd, 1);
        if (err_fd >= 0) dup2(err_fd, 2);
        execvp(argv[0], argv);
        _exit(127);
    }
    rc = osr_wait(pid);
    if (log_fd >= 0) close(log_fd);
    if (null_in >= 0) close(null_in);
    return rc < 0 ? 127 : rc;
}

/* run_as -- spawn_io over argv escalated to want_user (NULL: root), stdin from
 * in_fd (-1: inherited), stdout and stderr on /dev/null when null_out and
 * null_err ask. Returns the exit status. */
static int run_as(char *const argv[], const char *want_user, int in_fd,
                  int null_out, int null_err) {
    char **v = escalate(argv, want_user);
    int fd = (null_out || null_err) ? open("/dev/null", O_WRONLY) : -1;
    int rc = spawn_io(v, in_fd, null_out ? fd : -1, null_err ? fd : -1);

    if (fd >= 0) close(fd);
    free(v);
    return rc;
}

/* --- theme-only mode ------------------------------------------------------ */

static int theme_only = -1; /* -1: $OSR_THEME_ONLY not read yet */

int osr_theme_only(void) {
    if (theme_only < 0) theme_only = *env_str("OSR_THEME_ONLY", "") != '\0';
    return theme_only;
}

void osr_set_theme_only(int on) { theme_only = on ? 1 : 0; }

int osr_theme_only_skip(const char *verb) {
    osr_debugf("theme-apply: skipped %s", verb);
    return 1;
}

/* can_root -- may a theme apply run a root command: root, Termux, or a sudo
 * ticket already in hand. Asked once: a hotkey has no terminal to type a
 * password into, and a blocked sudo prompt would hang the switch. A few
 * theme layers are root-owned (the LightDM greeter's conf in /etc). */
static int can_root(void) {
    static int answer = -1;
    char *argv[4];

    if (answer >= 0) return answer;
    if (getuid() == 0 || osr_on_termux()) {
        answer = 1;
        return answer;
    }
    argv[0] = (char *)"sudo";
    argv[1] = (char *)"-n";
    argv[2] = (char *)"true";
    argv[3] = NULL;
    answer = osr_run_quiet(argv) == 0;
    return answer;
}

int osr_run(char *const argv[]) { return spawn_io(argv, -1, -1, -1); }

int osr_run_root(char *const argv[]) {
    if (osr_theme_only() && !can_root()) {
        osr_debugf("theme-apply: no sudo ticket - skipped root step: %s",
                   argv[0]);
        return 0;
    }
    return run_as(argv, NULL, -1, 0, 0);
}

int osr_run_root_quiet(char *const argv[]) {
    return run_as(argv, NULL, -1, 1, 1);
}

int osr_run_user_quiet(char *const argv[]) {
    return run_as(argv, osr_mod_user(), -1, 1, 1);
}

int osr_run_user(char *const argv[]) {
    return run_as(argv, osr_mod_user(), -1, 0, 0);
}

int osr_run_in(char *const argv[], int in_fd) {
    return spawn_io(argv, in_fd, -1, -1);
}

int osr_run_user_in(char *const argv[], int in_fd) {
    return run_as(argv, osr_mod_user(), in_fd, 0, 0);
}

int osr_run_user_quiet_in(char *const argv[], int in_fd) {
    return run_as(argv, osr_mod_user(), in_fd, 1, 0);
}

int osr_run_root_in(char *const argv[], int in_fd) {
    return run_as(argv, NULL, in_fd, 0, 0);
}

int osr_run_root_quiet_in(char *const argv[], int in_fd) {
    return run_as(argv, NULL, in_fd, 1, 0);
}

int osr_initramfs_regen(void) {
    char *argv[5];

    if (osr_theme_only()) return osr_theme_only_skip("initramfs regeneration");

    /* dracut first: Debian with dracut installed boots the dracut image.
     * mkinitcpio -P and update-initramfs -k all rebuild every installed
     * kernel, since the next boot may pick one newer than the running one;
     * dracut --force rebuilds the running kernel's. */
    if (osr_have_cmd("dracut")) {
        osr_info("Rebuilding the initramfs (dracut)");
        argv[0] = (char *)"dracut";
        argv[1] = (char *)"--force";
        argv[2] = NULL;
        return osr_run_root(argv) == 0;
    }
    if (osr_have_cmd("mkinitcpio")) {
        osr_info("Rebuilding the initramfs (mkinitcpio)");
        argv[0] = (char *)"mkinitcpio";
        argv[1] = (char *)"-P";
        argv[2] = NULL;
        return osr_run_root(argv) == 0;
    }
    if (osr_have_cmd("update-initramfs")) {
        osr_info("Rebuilding the initramfs (update-initramfs)");
        argv[0] = (char *)"update-initramfs";
        argv[1] = (char *)"-u";
        argv[2] = (char *)"-k";
        argv[3] = (char *)"all";
        argv[4] = NULL;
        return osr_run_root(argv) == 0;
    }
    osr_warn(
        "no initramfs generator found (dracut/mkinitcpio/update-initramfs) - "
        "skipping the rebuild");
    return 1;
}

/* persist_cap -- install the apt or pacman hook that reapplies `setcap caps
 * path` after the package owning path is upgraded: dpkg and pacman replace
 * the file, and the replacement carries no xattrs. A hook, not a package
 * hold: a hold is user state lib/pkg.c refuses to create (§2). dnf, xbps, apk
 * and portage have no such drop-in, so there the loss is warned about. */
static void persist_cap(const char *caps, const char *setcap,
                        const char *path) {
    /* Over 40 lines: one hook text per package manager, apt and pacman. */
    const char *mgr = osr_mod_pkg();
    const char *base = strrchr(path, '/');
    Str file, body;

    base = (base != NULL) ? base + 1 : path;
    str_initv(&file, &body, (Str *)NULL);

    if (strcmp(mgr, "apt") == 0) {
        str_addzz(&file, env_str("OSR_APT_CONF_DIR", "/etc/apt/apt.conf.d"),
                  "/99-osr-setcap-", base, (const char *)NULL);
        str_addz(&body,
                 "// managed by os-rice: dpkg drops file capabilities on\n"
                 "// every unpack, and the program stops working as itself\n"
                 "// with no error anywhere. Reapplied after each dpkg run.\n"
                 "DPkg::Post-Invoke { \"test -x ");
        str_addzz(&body, path, " && ", setcap, " ", caps, " ", path,
                  " || true\"; };\n", (const char *)NULL);
    } else if (strcmp(mgr, "pacman") == 0) {
        const char *dir = env_str("OSR_PACMAN_HOOK_DIR", "/etc/pacman.d/hooks");
        char *argv[4];
        argv[0] = (char *)"mkdir";
        argv[1] = (char *)"-p";
        argv[2] = (char *)dir;
        argv[3] = NULL;
        (void)osr_run_root_quiet(argv);
        str_addzz(&file, dir, "/99-osr-setcap-", base, ".hook",
                  (const char *)NULL);
        /* Type = Path: the hook targets the file, so it needs no knowledge of
         * which package ships it. */
        str_addz(&body,
                 "# managed by os-rice: pacman replaces the file on upgrade\n"
                 "# and the replacement carries no capabilities.\n"
                 "[Trigger]\nOperation = Install\nOperation = Upgrade\n"
                 "Type = Path\nTarget = ");
        str_addzz(&body, path[0] == '/' ? path + 1 : path,
                  "\n\n[Action]\nDescription = Restoring ", caps, " on ", base,
                  "\nWhen = PostTransaction\nExec = ", setcap, " ", caps, " ",
                  path, "\n", (const char *)NULL);
    } else {
        osr_warnf(
            "%s has no package hook here - %s loses %s on its next upgrade, "
            "rerun the module to restore it",
            mgr, base, caps);
    }

    if (file.len > 0 && !osr_write_root(str_text(&file), str_text(&body)))
        osr_warnf("could not write %s - %s loses %s on its next upgrade",
                  str_text(&file), base, caps);
    str_freev(&file, &body, (Str *)NULL);
}

int osr_setcap(const char *caps, const char *cmd) {
    Str path, setcap;
    char *argv[4];
    int ok = 0;

    if (!osr_have_cmd(cmd)) return 0;
    str_initv(&path, &setcap, (Str *)NULL);
    if (!osr_path_lookup("setcap", &setcap)) {
        osr_warnf("setcap is missing - %s will not get %s", cmd, caps);
    } else if (osr_path_lookup(cmd, &path)) {
        argv[0] = (char *)str_text(&setcap);
        argv[1] = (char *)caps;
        argv[2] = (char *)str_text(&path);
        argv[3] = NULL;
        ok = osr_run_root_quiet(argv) == 0;
        if (ok) {
            osr_infof("%s granted %s", str_text(&path), caps);
            persist_cap(caps, str_text(&setcap), str_text(&path));
        } else {
            osr_warnf("could not grant %s to %s", caps, str_text(&path));
        }
    }
    str_freev(&path, &setcap, (Str *)NULL);
    return ok;
}

/* capture -- run argv, append its stdout to out, and fold stderr into the same
 * pipe when merge_err (else discard it). Returns 1 when it exited 0. */
static int capture(char *const argv[], Str *out, int merge_err) {
    int fds[2];
    pid_t pid;

    osr_log_argv(argv);
    if (pipe(fds) != 0) return 0;
    pid = osr_fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        dup2(fds[1], 1);
        if (merge_err) {
            dup2(fds[1], 2);
        } else {
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                dup2(devnull, 2);
                close(devnull);
            }
        }
        close(fds[0]);
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    for (;;) {
        char buf[512];
        long n = (long)read(fds[0], buf, sizeof(buf));
        if (n <= 0) break;
        str_add(out, buf, (size_t)n);
    }
    close(fds[0]);
    return osr_wait(pid) == 0;
}

int osr_run_capture(char *const argv[], Str *out) {
    return capture(argv, out, 0);
}

int osr_run_capture_err(char *const argv[], Str *out) {
    return capture(argv, out, 1);
}

int osr_run_root_capture(char *const argv[], Str *out) {
    char **v = escalate(argv, NULL);
    int ok = capture(v, out, 1);
    free(v);
    return ok;
}

int osr_run_user_capture(char *const argv[], Str *out) {
    char **v = escalate(argv, osr_mod_user());
    int ok = capture(v, out, 0);
    free(v);
    return ok;
}

/* detach_stdin -- put this step child's stdin on /dev/null. A captured step
 * cannot be interactive, and a terminal on stdin only lets it hang: under
 * sudo-rs (Ubuntu 26.04) apt's terminal handoff to dpkg leaves the
 * pre-configure fork stopped and apt waiting forever, which -y and
 * DEBIAN_FRONTEND=noninteractive do not prevent. Streamed steps keep stdin
 * (a source build may prompt), and sudo reads /dev/tty either way. */
static void detach_stdin(void) {
    int null_fd = open("/dev/null", O_RDONLY);
    if (null_fd >= 0) {
        dup2(null_fd, 0);
        if (null_fd > 2) close(null_fd);
    }
}

/* await_step -- paint the step window until child pid exits, then append its
 * log to the run log. A failure shows the log's tail and is fatal. */
static void await_step(pid_t pid, const char *desc, const char *log_path) {
    int rc;
    int painted;

    /* spin_child, not spin_pid: this pid is ours, and an exited child stays a
     * pid until it is reaped - polling kill(pid, 0) would spin forever. */
    painted = osr_ui_spin_child(pid, desc, log_path, &rc);
    osr_ui_append_log(log_path);
    osr_ui_result(painted, rc == 0, desc);
    if (rc != 0) {
        osr_ui_fail_tail(20, log_path);
        osr_die("%s failed", desc);
    }
}

/* run_step -- the body of osr_run_step (argv set) and osr_step (fn set): the
 * child runs with a per-step log on stdout and stderr while lib/ui.c paints,
 * or streamed when the UI is not live or the log cannot be opened (§3).
 * Fatal on failure; returns 0 only when the child could not be forked. */
static int run_step(const char *desc, char *const argv[], int (*fn)(void *ctx),
                    void *ctx) {
    Str log_path;
    int fd = -1;
    pid_t pid;

    str_init(&log_path);
    if (osr_ui_live()) {
        str_addzz(&log_path, env_str("OSR_LOG", "/tmp/os-rice.log"), ".step",
                  (const char *)NULL);
        fd = open(str_text(&log_path), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    }
    if (fd < 0) {
        str_free(&log_path);
        osr_info(desc);
        if (argv != NULL ? osr_run(argv) != 0 : !fn(ctx))
            osr_die("%s failed", desc);
        return 1;
    }

    if (argv != NULL) osr_log_argv(argv);
    pid = osr_fork();
    if (pid == 0) {
        detach_stdin();
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
        if (argv == NULL) _exit(fn(ctx) ? 0 : 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fd);
    if (pid > 0) await_step(pid, desc, str_text(&log_path));
    str_free(&log_path);
    return pid > 0;
}

int osr_run_step(const char *desc, char *const argv[]) {
    return run_step(desc, argv, NULL, NULL);
}

int osr_run_step_root(const char *desc, char *const argv[]) {
    char **v = escalate(argv, NULL);
    int ok = osr_run_step(desc, v);
    free(v);
    return ok;
}

int osr_run_step_user(const char *desc, char *const argv[]) {
    char **v = escalate(argv, osr_mod_user());
    int ok = osr_run_step(desc, v);
    free(v);
    return ok;
}

int osr_step_try(const char *desc, int (*fn)(void *ctx), void *ctx) {
    pid_t pid;

    /* In a child of its own, so the osr_die of a failing step ends only it.
     * The child paints its own step window, below the board, not in it. */
    osr_board_suspend();
    pid = osr_fork();
    if (pid < 0) return 0;
    if (pid == 0) _exit(osr_step(desc, fn, ctx) ? 0 : 1);
    return osr_wait(pid) == 0;
}

int osr_step(const char *desc, int (*fn)(void *ctx), void *ctx) {
    return run_step(desc, NULL, fn, ctx);
}

/* --- files ---------------------------------------------------------------- */

/* run_tee -- `tee [-a] <path>` through run (one of the *_quiet_in runners,
 * which picks the identity), text on stdin. tee because the write must happen
 * as that identity. The text goes through a scratch file rather than a pipe,
 * so a payload larger than a pipe buffer cannot wedge (osr_scratch_fd). */
static int run_tee(const char *path, const char *text, int append,
                   int (*run)(char *const argv[], int in_fd)) {
    char *argv[4];
    int fd, rc;

    fd = osr_scratch_fd("tee", text, strlen(text));
    if (fd < 0) return 0;
    argv[0] = (char *)"tee";
    argv[1] = append ? (char *)"-a" : (char *)path;
    argv[2] = append ? (char *)path : NULL;
    argv[3] = NULL;
    rc = run(argv, fd);
    osr_scratch_close(fd);
    return rc == 0;
}

int osr_write_root(const char *path, const char *text) {
    return run_tee(path, text, 0, osr_run_root_quiet_in);
}
int osr_append_root(const char *path, const char *text) {
    return run_tee(path, text, 1, osr_run_root_quiet_in);
}

int osr_write_user(const char *path, const char *text) {
    return run_tee(path, text, 0, osr_run_user_quiet_in);
}
int osr_append_user(const char *path, const char *text) {
    return run_tee(path, text, 1, osr_run_user_quiet_in);
}

int osr_mkdir_p_all(const char *const dirs[]) {
    char **argv;
    size_t n = 0, i;
    int rc;

    while (dirs[n] != NULL) n++;
    argv = (char **)malloc((n + 3) * sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argv[0] = (char *)"mkdir";
    argv[1] = (char *)"-p";
    for (i = 0; i < n; i++) argv[2 + i] = (char *)dirs[i];
    argv[2 + n] = NULL;
    rc = osr_run_user(argv);
    free(argv);
    return rc == 0;
}

int osr_mkdir_p(const char *dir) {
    const char *one[2];
    one[0] = dir;
    one[1] = NULL;
    return osr_mkdir_p_all(one);
}

int osr_chmod(const char *mode, const char *path, int as_root) {
    char *argv[4];
    argv[0] = (char *)"chmod";
    argv[1] = (char *)mode;
    argv[2] = (char *)path;
    argv[3] = NULL;
    return (as_root ? osr_run_root(argv) : osr_run_user(argv)) == 0;
}

int osr_mkdir_p_root(const char *dir) {
    char *argv[4];
    argv[0] = (char *)"mkdir";
    argv[1] = (char *)"-p";
    argv[2] = (char *)dir;
    argv[3] = NULL;
    return osr_run_root(argv) == 0;
}

int osr_cp(const char *src, const char *dst, int as_root) {
    char *argv[5];
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-f";
    argv[2] = (char *)src;
    argv[3] = (char *)dst;
    argv[4] = NULL;
    return (as_root ? osr_run_root(argv) : osr_run_user(argv)) == 0;
}

/* dir_of -- `dirname path` appended to out: "." without a slash, "/" for a
 * file at the root. */
static void dir_of(Str *out, const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        str_addc(out, '.');
        return;
    }
    if (slash == path) {
        str_addc(out, '/');
        return;
    }
    str_add(out, path, (size_t)(slash - path));
}

int osr_install_file(const char *src, const char *dst) {
    Str dir;

    if (!file_exists(src)) {
        osr_warnf("install: source not found: %s", src);
        return 0;
    }
    if (file_exists(dst) && osr_files_equal(src, dst)) return 1; /* §2 */
    (void)osr_backup_once(dst, 0);
    str_init(&dir);
    dir_of(&dir, dst);
    osr_mkdir_p(str_text(&dir));
    str_free(&dir);
    return osr_cp(src, dst, 0);
}

/* seed -- write content to dst once, as root or as the riced user, creating
 * its directory. An existing dst is success: §5 makes a seeded file the
 * machine's the moment it exists, so a rerun must not overwrite an edit. */
static int seed(const char *dst, const char *content, int as_root) {
    Str dir;

    if (file_exists(dst)) return 1;

    str_init(&dir);
    dir_of(&dir, dst);
    if (as_root)
        osr_mkdir_p_root(str_text(&dir));
    else
        osr_mkdir_p(str_text(&dir));
    str_free(&dir);

    osr_infof("seeding %s", dst);
    return as_root ? osr_write_root(dst, content)
                   : osr_write_user(dst, content);
}

int osr_seed_file(const char *dst, const char *content) {
    return seed(dst, content, 0);
}

int osr_seed_file_root(const char *dst, const char *content) {
    return seed(dst, content, 1);
}

int osr_ensure_line(const char *file, const char *line) {
    Str text;
    char *buf;
    size_t len;
    int present = 0;
    int unterminated = 0;
    int ok = 1;

    str_init(&text);
    dir_of(&text, file);
    osr_mkdir_p(str_text(&text));
    str_reset(&text);

    buf = slurp(file, &len);
    if (buf != NULL) {
        size_t nlen = strlen(line);
        size_t i;
        for (i = 0; i + nlen <= len && !present; i++)
            if (memcmp(buf + i, line, nlen) == 0) present = 1;
        unterminated = len > 0 && buf[len - 1] != '\n';
        free(buf);
    }
    if (!present) {
        /* Else the line would be glued onto the file's last one. */
        if (unterminated) str_addc(&text, '\n');
        str_addzz(&text, line, "\n", (const char *)NULL);
        ok = osr_append_user(file, str_text(&text));
    }
    str_free(&text);
    return ok;
}

#else /* _WIN32 */

/* --- the Windows body ------------------------------------------------------
 *
 * Where it diverges from the POSIX body, and why some functions here are much
 * shorter:
 *
 * PRIVILEGE IS PER PROCESS. There is no sudo: a run that needs Administrator
 * elevates itself once, up front (lib/elevate.h), so the as_root and as_user
 * runners are the same act here. They stay distinct functions because a
 * module still means two things by them; the profile a config lands in is
 * osr_mod_home's question (--user-home across the elevation).
 *
 * THERE IS NO FORK. osr_step calls its function directly, after printing its
 * description; the step is not isolated from the process that ran it.
 *
 * A COMMAND IS A LINE. CreateProcess takes one command line, so every argv is
 * joined and quoted by win_cmdline, the one lossy step in this body.
 *
 * THERE IS ONE INIT SYSTEM, the SCM, driven through sc.exe; lib/servicemap/
 * has no Windows file because a Windows service's name is the name used.
 * ------------------------------------------------------------------------- */

#include "common.h"
#include "module.h"
#include "ui.h"
#include "render.h"
#include "elevate.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>

#define OSR_WIN_CMD_MAX 4096

/* --- what the module was given --------------------------------------------
 * Read from the environment, as on POSIX: `osr detect` (lib/windetect.c) puts
 * them there, and osr.c resolves OSR_ROOT/OSR_DOTFILES from the executable's
 * location when nothing else has.
 * ------------------------------------------------------------------------- */

const char *osr_mod_root(void) { return env_str("OSR_ROOT", "."); }
const char *osr_mod_dotfiles(void) {
    return env_str("OSR_DOTFILES", "../config");
}
const char *osr_mod_user(void) {
    return env_str("OSR_USER", env_str("USERNAME", ""));
}
const char *osr_mod_home(void) {
    return env_str("OSR_HOME", env_str("USERPROFILE", ""));
}
const char *osr_mod_theme(void) { return env_str("OSR_THEME", ""); }
const char *osr_mod_theme_dir(void) { return env_str("OSR_THEME_DIR", ""); }
const char *osr_mod_pkg(void) { return env_str("OSR_PKG", "windows"); }
const char *osr_mod_distro(void) { return env_str("OSR_DISTRO", "windows"); }
const char *osr_mod_init(void) { return env_str("OSR_INIT", "scm"); }

/* --- theme-only mode (§6a) ------------------------------------------------ */

static int theme_only = 0;

int osr_theme_only(void) { return theme_only; }
void osr_set_theme_only(int on) { theme_only = on ? 1 : 0; }

int osr_theme_only_skip(const char *verb) {
    osr_debugf("theme-only: skipping %s", verb);
    return 1;
}

/* --- composing a command line -------------------------------------------- */

/* put_char -- append c to the command line being built in out, keeping room
 * for the NUL. Returns 0, with out emptied, when it would not fit. */
static int put_char(char *out, unsigned long out_sz, unsigned long *len,
                    char c) {
    if (*len + 1 >= out_sz) {
        out[0] = '\0';
        return 0;
    }
    out[(*len)++] = c;
    return 1;
}

/* win_cmdline -- join argv into the one command line CreateProcess and the
 * CRT's spawn family take, into out. An argument with a space, a tab or a
 * quote (or an empty one) is quoted and its quotes doubled, which cmd.exe and
 * the CRT parser agree on for what this tree passes (paths, package ids,
 * flags). Not a general Win32 quoting routine: an argument ending in a
 * backslash inside quotes goes through a file instead. Returns 0, with out
 * empty, when the line would not fit: a truncated line is another command. */
static int win_cmdline(char *out, unsigned long out_sz, char *const argv[]) {
    unsigned long len = 0;
    int i;

    if (out_sz == 0) return 0;
    out[0] = '\0';

    for (i = 0; argv[i] != NULL; i++) {
        const char *a = argv[i];
        int needs_quote = (*a == '\0') || strpbrk(a, " \t\"") != NULL;
        const char *p;

        if (i > 0 && !put_char(out, out_sz, &len, ' ')) return 0;
        if (needs_quote && !put_char(out, out_sz, &len, '"')) return 0;
        for (p = a; *p != '\0'; p++) {
            if (*p == '"' && !put_char(out, out_sz, &len, '"')) return 0;
            if (!put_char(out, out_sz, &len, *p)) return 0;
        }
        if (needs_quote && !put_char(out, out_sz, &len, '"')) return 0;
    }
    out[len] = '\0';
    return 1;
}

/* --- running things ------------------------------------------------------- */

/* spawn_redirected -- run argv and return its exit status (127 when it could
 * not be started). in_fd, out_fd and err_fd, when not -1, replace this
 * process's stdin, stdout and stderr for the duration; the originals are
 * restored before returning. */
static int spawn_redirected(char *const argv[], int in_fd, int out_fd,
                            int err_fd) {
    int saved[3];
    int wants[3];
    intptr_t rc;
    int i;
    /* Under the board, as spawn_io on POSIX: uncaptured output to the run
     * log, and no console to read a prompt nobody can see from. */
    int log_fd = out_fd < 0 || err_fd < 0 ? osr_board_log_fd() : -1;
    int null_in = -1;

    osr_log_argv(argv);
    if (log_fd >= 0) {
        if (out_fd < 0) out_fd = log_fd;
        if (err_fd < 0) err_fd = log_fd;
        if (in_fd < 0) in_fd = null_in = _open("NUL", _O_RDONLY);
    }
    wants[0] = in_fd;
    wants[1] = out_fd;
    wants[2] = err_fd;

    fflush(stdout);
    fflush(stderr);

    for (i = 0; i < 3; i++) {
        saved[i] = -1;
        if (wants[i] < 0) continue;
        saved[i] = _dup(i);
        _dup2(wants[i], i);
    }

    rc = _spawnvp(_P_WAIT, argv[0], (const char *const *)argv);

    for (i = 0; i < 3; i++) {
        if (saved[i] < 0) continue;
        _dup2(saved[i], i);
        _close(saved[i]);
    }
    if (log_fd >= 0) _close(log_fd);
    if (null_in >= 0) _close(null_in);

    return (rc < 0) ? 127 : (int)rc;
}

/* devnull -- a descriptor open for writing on NUL, or -1. The caller closes
 * it. */
static int devnull(void) { return _open("NUL", _O_WRONLY); }

int osr_run(char *const argv[]) { return spawn_redirected(argv, -1, -1, -1); }

int osr_run_root(char *const argv[]) { return osr_run(argv); }
int osr_run_user(char *const argv[]) { return osr_run(argv); }

/* run_quiet -- osr_run with stdout and stderr on NUL. */
static int run_quiet(char *const argv[]) {
    int null_fd = devnull();
    int rc = spawn_redirected(argv, -1, null_fd, null_fd);
    if (null_fd >= 0) _close(null_fd);
    return rc;
}

int osr_run_root_quiet(char *const argv[]) { return run_quiet(argv); }
int osr_run_user_quiet(char *const argv[]) { return run_quiet(argv); }

int osr_run_in(char *const argv[], int in_fd) {
    return spawn_redirected(argv, in_fd, -1, -1);
}

int osr_run_user_in(char *const argv[], int in_fd) {
    return spawn_redirected(argv, in_fd, -1, -1);
}

int osr_run_root_in(char *const argv[], int in_fd) {
    return spawn_redirected(argv, in_fd, -1, -1);
}

/* run_quiet_in -- osr_run with stdin from in_fd and stdout on NUL. */
static int run_quiet_in(char *const argv[], int in_fd) {
    int null_fd = devnull();
    int rc = spawn_redirected(argv, in_fd, null_fd, -1);
    if (null_fd >= 0) _close(null_fd);
    return rc;
}

int osr_run_user_quiet_in(char *const argv[], int in_fd) {
    return run_quiet_in(argv, in_fd);
}
int osr_run_root_quiet_in(char *const argv[], int in_fd) {
    return run_quiet_in(argv, in_fd);
}

int osr_initramfs_regen(void) { return 1; }

int osr_setcap(const char *caps, const char *cmd) {
    /* A Windows privilege belongs to a token, not to a file. Quiet, because a
     * module that asks would otherwise warn on every run. */
    (void)caps;
    osr_debugf("setcap: not a Windows concept, %s left as installed", cmd);
    return 0;
}

/* capture -- run argv through _popen (the command is a line by now, and that
 * is what _popen runs), append its stdout to out, and fold stderr in when
 * merge_err (else discard it). Returns 1 when it exited 0. */
static int capture(char *const argv[], Str *out, int merge_err) {
    char cmd[OSR_WIN_CMD_MAX];
    char buf[512];
    FILE *fp;
    int rc;

    osr_log_argv(argv);
    if (!win_cmdline(cmd, sizeof(cmd), argv)) return 0;
    if (merge_err) {
        if (strlen(cmd) + 6 >= sizeof(cmd)) return 0;
        strcat(cmd, " 2>&1");
    } else {
        if (strlen(cmd) + 9 >= sizeof(cmd)) return 0;
        strcat(cmd, " 2>NUL");
    }

    fp = _popen(cmd, "r");
    if (fp == NULL) return 0;
    while (fgets(buf, (int)sizeof(buf), fp) != NULL) str_addz(out, buf);
    rc = _pclose(fp);
    return rc == 0;
}

int osr_run_capture(char *const argv[], Str *out) {
    return capture(argv, out, 0);
}
int osr_run_capture_err(char *const argv[], Str *out) {
    return capture(argv, out, 1);
}
int osr_run_root_capture(char *const argv[], Str *out) {
    return capture(argv, out, 1);
}
int osr_run_user_capture(char *const argv[], Str *out) {
    return capture(argv, out, 0);
}

/* --- steps ---------------------------------------------------------------- */

int osr_run_step(const char *desc, char *const argv[]) {
    char cmd[OSR_WIN_CMD_MAX];

    /* osr_run_step_cmd (lib/ui.h) reports and returns, for callers that carry
     * on; a module step ends the run here. */
    if (!win_cmdline(cmd, sizeof(cmd), argv))
        osr_die("%s failed (command line too long)", desc);
    if (osr_run_step_cmd(desc, cmd) != 0) osr_die("%s failed", desc);
    return 1;
}

int osr_run_step_root(const char *desc, char *const argv[]) {
    return osr_run_step(desc, argv);
}
int osr_run_step_user(const char *desc, char *const argv[]) {
    return osr_run_step(desc, argv);
}

int osr_step(const char *desc, int (*fn)(void *ctx), void *ctx) {
    osr_infof("%s", desc);
    if (!fn(ctx)) osr_die("%s failed", desc);
    return 1;
}

int osr_step_try(const char *desc, int (*fn)(void *ctx), void *ctx) {
    osr_infof("%s", desc);
    if (!fn(ctx)) {
        osr_warnf("%s failed -- continuing", desc);
        return 0;
    }
    return 1;
}

/* --- files -----------------------------------------------------------------
 * Every write is a plain write: the POSIX `sudo -u` split between installer
 * and riced account is, here, the profile a path resolves in (osr_mod_home),
 * not the identity of the writing call.
 * ------------------------------------------------------------------------- */

/* dir_of -- the directory part of path into out, either separator, "." when
 * there is none. */
static void dir_of(Str *out, const char *path) {
    const char *fwd = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    const char *slash = fwd;

    if (back != NULL && (slash == NULL || back > slash)) slash = back;
    str_reset(out);
    if (slash == NULL)
        str_addc(out, '.');
    else
        str_add(out, path, (size_t)(slash - path));
}

int osr_mkdir_p(const char *dir) {
    Str part;
    const char *p;
    int ok = 1;

    if (dir == NULL || *dir == '\0') return 0;

    str_init(&part);
    for (p = dir;; p++) {
        if (*p == '/' || *p == '\\' || *p == '\0') {
            /* A bare drive letter ("C:") and the leading component of a UNC
             * path are not directories that can be created. */
            if (part.len > 0 && !(part.len == 2 && part.p[1] == ':')) {
                if (_mkdir(str_text(&part)) != 0 && errno != EEXIST) {
                    if (!dir_exists(str_text(&part))) ok = 0;
                }
            }
            if (*p == '\0') break;
        }
        str_addc(&part, *p);
    }
    str_free(&part);
    return ok;
}

int osr_mkdir_p_all(const char *const dirs[]) {
    size_t i;
    int ok = 1;
    for (i = 0; dirs[i] != NULL; i++) {
        if (!osr_mkdir_p(dirs[i])) ok = 0;
    }
    return ok;
}

int osr_mkdir_p_root(const char *dir) { return osr_mkdir_p(dir); }

int osr_cp(const char *src, const char *dst, int as_root) {
    (void)as_root;
    return CopyFileA(src, dst, FALSE) != 0;
}

/* write_file -- text written (append: appended) verbatim to path, creating
 * its directory: the body of all four write/append entry points. Warns and
 * returns 0 on failure. */
static int write_file(const char *path, const char *text, int append) {
    Str dir;
    FILE *fp;
    size_t len = strlen(text);
    int ok;

    str_init(&dir);
    dir_of(&dir, path);
    osr_mkdir_p(str_text(&dir));
    str_free(&dir);

    fp = fopen(path, append ? "ab" : "wb");
    if (fp == NULL) {
        osr_warnf("cannot write %s", path);
        return 0;
    }
    ok = (len == 0) || (fwrite(text, 1, len, fp) == len);
    fclose(fp);
    if (!ok) osr_warnf("short write to %s", path);
    return ok;
}

int osr_write_root(const char *path, const char *text) {
    return write_file(path, text, 0);
}
int osr_append_root(const char *path, const char *text) {
    return write_file(path, text, 1);
}
int osr_write_user(const char *path, const char *text) {
    return write_file(path, text, 0);
}
int osr_append_user(const char *path, const char *text) {
    return write_file(path, text, 1);
}

int osr_install_file(const char *src, const char *dst) {
    int ok;

    if (!file_exists(src)) {
        osr_warnf("install: %s does not exist", src);
        return 0;
    }
    if (osr_files_equal(src, dst)) return 1; /* §2 */

    (void)osr_backup_once(dst, 0);
    ok = osr_copy_file(src, dst);
    if (!ok) osr_warnf("install: could not write %s", dst);
    return ok;
}

/* seed -- write content to dst only when it is absent (§5). An existing dst
 * is success. */
static int seed(const char *dst, const char *content) {
    if (file_exists(dst)) return 1;
    return write_file(dst, content, 0);
}

int osr_seed_file(const char *dst, const char *content) {
    return seed(dst, content);
}
int osr_seed_file_root(const char *dst, const char *content) {
    return seed(dst, content);
}

int osr_ensure_line(const char *file, const char *line) {
    Str text;
    char *buf;
    size_t len, pos = 0;
    Line got;
    size_t want = strlen(line);
    int present = 0;
    int unterminated = 0;
    int ok;

    buf = slurp(file, &len);
    if (buf != NULL) {
        while (!present && next_line(buf, len, &pos, &got))
            present = got.len == want && memcmp(got.start, line, want) == 0;
        unterminated = len > 0 && buf[len - 1] != '\n';
        free(buf);
    }
    if (present) return 1;

    str_init(&text);
    /* Else the line would be glued onto the file's last one. */
    if (unterminated) str_addc(&text, '\n');
    str_addzz(&text, line, "\n", (const char *)NULL);
    ok = write_file(file, str_text(&text), 1);
    str_free(&text);
    return ok;
}

int osr_scoop_prefix(const char *app, Str *out) {
    char *argv[4];

    str_reset(out);
    if (!osr_have_cmd("scoop")) return 0;

    argv[0] = (char *)"scoop";
    argv[1] = (char *)"prefix";
    argv[2] = (char *)app;
    argv[3] = NULL;
    /* scoop prints "Could not find app path" on stdout and exits 0, so only
     * a directory that exists is an answer. */
    if (osr_run_capture(argv, out)) {
        str_trim_trailing(out, '\n');
        str_trim_trailing(out, '\r');
    }
    if (out->len > 0 && dir_exists(str_text(out))) return 1;
    str_reset(out);
    return 0;
}

#endif /* _WIN32 */

/* --- the same on both systems --------------------------------------------- */

int osr_have_cmd(const char *name) { return osr_path_lookup(name, NULL); }

int osr_backup_once(const char *path, int as_root) {
    Str bak;
    int ok = 1;

    if (!file_exists(path)) return 1;
    str_init(&bak);
    str_addzz(&bak, path, ".bak", (const char *)NULL);
    if (!file_exists(str_text(&bak)))
        ok = osr_cp(path, str_text(&bak), as_root);
    str_free(&bak);
    return ok;
}

int osr_install_layer(const char *src, const char *dst) {
    return osr_install_file(src, dst);
}

int osr_install_theme_layer(const char *app, const char *name,
                            const char *dst) {
    Str src;
    int is_temp = 0;
    int ok;

    str_init(&src);
    if (!osr_theme_source(&src, app, name, &is_temp)) {
        str_free(&src);
        return 0;
    }
    ok = osr_install_layer(str_text(&src), dst);
    if (is_temp) remove(str_text(&src));
    str_free(&src);
    return ok;
}

int osr_install_dotfile(const char *src, const char *dst) {
    Str from, to;
    int ok = 1;

    str_initv(&from, &to, (Str *)NULL);
    str_addzz(&from, osr_mod_dotfiles(), "/", src, (const char *)NULL);
    str_addzz(&to, osr_mod_home(), "/", dst, (const char *)NULL);
    if (file_exists(str_text(&from)))
        ok = osr_install_layer(str_text(&from), str_text(&to));
    str_freev(&from, &to, (Str *)NULL);
    return ok;
}

int osr_install_theme_file(const char *rel) {
    Str from, to;
    int ok = 1;

    if (*osr_mod_theme_dir() == '\0') return 1;
    str_initv(&from, &to, (Str *)NULL);
    str_addzz(&from, osr_mod_theme_dir(), "/config/", rel, (const char *)NULL);
    str_addzz(&to, osr_mod_home(), "/.config/", rel, (const char *)NULL);
    if (file_exists(str_text(&from)))
        ok = osr_install_layer(str_text(&from), str_text(&to));
    str_freev(&from, &to, (Str *)NULL);
    return ok;
}

int osr_rm_rf_user(const char *path) {
    char *argv[4];
    argv[0] = (char *)"rm";
    argv[1] = (char *)"-rf";
    argv[2] = (char *)path;
    argv[3] = NULL;
    return osr_run_user(argv) == 0;
}

int osr_chown_r(const char *owner, const char *dir) {
#ifdef _WIN32
    (void)owner;
    (void)dir;
    return 1;
#else
    char *argv[5];
    Str who;
    int ok;

    str_init(&who);
    if (owner != NULL)
        str_addz(&who, owner);
    else
        str_addzz(&who, osr_mod_user(), ":", (const char *)NULL);
    argv[0] = (char *)"chown";
    argv[1] = (char *)"-R";
    argv[2] = who.p;
    argv[3] = (char *)dir;
    argv[4] = NULL;
    ok = osr_run_root_quiet(argv) == 0;
    str_free(&who);
    return ok;
#endif
}

int osr_run_sh_user(const char *desc, const char *script) {
    char *argv[4];
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)script;
    argv[3] = NULL;
    return osr_run_step_user(desc, argv);
}
