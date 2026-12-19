/* lib/install.c -- the installer: `osr install run`, which install.sh execs,
 * and the subcommands that decide and print:
 *
 *   usage                     the help text
 *   list-rices|list-modules   the two directory listings
 *                             (--list/--list-modules)
 *   parse-args <argv...>      the option loop, as shell assignments to eval
 *   manifest <rice.list>      the manifest parser: modules + require: lines
 *   count <list>              the step denominator (§3), i.e. how many modules
 *   report base               distro/pkg/kernel/user, from the exported facts
 *   report hw                 the cpu/ram/hwaccel lines, same source
 *   final <mode> <mods> <verb> <rice>   the closing [DONE] line
 *   run <argv...>             the whole installer
 *
 * The report and final lines go through common.h's log_line, so the palette
 * and the `%-8s` tag stay in one implementation. test/unit_c/install_test.c
 * states what the runner must do with an option loop and a manifest.
 *
 * One runner on both systems. The privilege warm-up differs in mechanism
 * (privilege_warmup), and the DMI re-probe has no Windows counterpart.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "common.h"
#include "cmds.h"
#include "apply.h"
#include "config.h"
#include "module.h"
#include "preflight.h"
#include "reload.h"
#include "elevate.h"
#include "ui.h"

#include <time.h>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* The module running now and the process running it, for stopped_hint. */
static const char *running_mod = NULL;
static long running_pid = 0;

/* ---------------------------------------------------------------------
 * the two listings
 * ------------------------------------------------------------------ */

/* list_dir -- print "  <name>" for each entry of $OSR_ROOT/<dir> that holds
 * <marker>. A missing directory lists nothing rather than failing. */
static void list_dir(const char *dir, const char *marker) {
    Str path, names, out;
    size_t pos = 0;
    Line line;

    str_init(&path);
    str_addzz(&path, osr_mod_root(), "/", dir, (const char *)NULL);

    str_init(&names);
    osr_list_dir(&names, str_text(&path), marker, NULL);
    str_free(&path);

    str_init(&out);
    while (next_line(str_text(&names), names.len, &pos, &line)) {
        str_addz(&out, "  ");
        str_add(&out, line.start, line.len);
        str_addc(&out, '\n');
    }
    str_free(&names);
    out_flush(&out);
    str_free(&out);
}

/* by_name -- qsort order for C strings, by the locale's collation. */
static int by_name(const void *a, const void *b) {
    return strcoll(*(const char *const *)a, *(const char *const *)b);
}

/* cmd_list_modules -- the registry's modules, in the locale's order. */
static void cmd_list_modules(void) {
    Str all;
    Str out;
    char **names = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t pos = 0;
    Line line;
    size_t i;

    str_init(&all);
    osr_module_names(&all);

    while (next_line(str_text(&all), all.len, &pos, &line)) {
        if (line.len == 0) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 64;
            names = (char **)realloc(names, cap * sizeof(char *));
            if (names == NULL) osr_die_oom();
        }
        names[count] = (char *)malloc(line.len + 1);
        if (names[count] == NULL) osr_die_oom();
        memcpy(names[count], line.start, line.len);
        names[count][line.len] = '\0';
        count++;
    }
    if (count > 1) qsort(names, count, sizeof(char *), by_name);

    str_init(&out);
    for (i = 0; i < count; i++) {
        str_addzz(&out, "  ", names[i], "\n", (const char *)NULL);
        free(names[i]);
    }
    free(names);
    out_flush(&out);
    str_freev(&out, &all, (Str *)NULL);
}

/* ---------------------------------------------------------------------
 * usage
 * ------------------------------------------------------------------ */

/* usage_to -- the install.sh help, to fp. */
static void usage_to(FILE *fp) {
    Str o;
    str_init(&o);
    str_addzz(
        &o, "Usage:\n",
        "  install.sh [--user <name>] [--verbose] [--theme <name>] <rice>\n",
        "                                                    install a rice\n",
        "  install.sh --module [--theme <name>] <name>...    install module(s), no rice\n",
        "  install.sh --theme-only --theme <name>            apply a theme only (no\n",
        "                                                    packages, no sudo) - see osr\n",
        "  install.sh --list                                 list available rices\n",
        "  install.sh --list-themes                          list available themes\n",
        "  install.sh --list-modules                         list available modules\n",
        "\n", "  <rice>            name of a directory under os-rice/rices/\n",
        "  --module          treat positionals as module names, not a rice\n",
        "  --theme <name>    which theme supplies the 90-* appearance layers. In rice\n",
        "                    mode it overrides the manifest's own `theme:`; in --module\n",
        "                    mode it is the interactive picker's answer (default theme\n",
        "                    if no TTY)\n",
        "  --user <name>     account to install for (default: invoking user)\n",
        "  --verbose         stream command output instead of spinners\n",
        (const char *)NULL);
    fwrite(str_text(&o), 1, o.len, fp);
    fflush(fp);
    str_free(&o);
}

/* cmd_usage -- the help on stdout: `--help` is an answer. The two paths that
 * end in "you did not say what to install" send it to stderr instead. */
static void cmd_usage(void) { usage_to(stdout); }

/* ---------------------------------------------------------------------
 * the option loop
 * ------------------------------------------------------------------ */

/* Args -- what the option loop decided. `action` is set only for the paths
 * that end the run right there (a listing, the help, a bad option);
 * everything else leaves it empty and the run continues with the rest of the
 * fields. An option missing its operand is the action "missing-arg", reported
 * like every other bad input: "[ERROR] --user needs a name", exit 1. */
typedef struct {
    const char *user;
    const char *theme;
    const char *module_mode;
    const char *theme_only;
    const char *no_reload;
    const char *action;
    const char *action_arg;
    int verbose;
    Str pos;
} Args;

/* parse_args -- the install.sh options in argv into a. a->pos holds the
 * positionals, each after a space; the caller frees it. */
static void parse_args(Args *a, int argc, char **argv) {
    /* Over 40 lines: one branch per option. */
    const char *user = "";
    const char *theme = "";
    const char *module_mode = "";
    const char *theme_only = "";
    const char *no_reload = "";
    const char *action = "";
    const char *action_arg = "";
    int verbose = 0;
    int i;
    Str pos;

    str_init(&pos);
    for (i = 0; i < argc && action[0] == '\0'; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--user") == 0 || strcmp(arg, "--theme") == 0) {
            int is_user = (strcmp(arg, "--user") == 0);
            if (i + 1 >= argc || argv[i + 1][0] == '\0') {
                action = "missing-arg";
                action_arg = is_user ? "--user needs a name"
                                     : "--theme needs a theme name";
                break;
            }
            if (is_user)
                user = argv[i + 1];
            else
                theme = argv[i + 1];
            i++;
        } else if (strcmp(arg, "--theme-only") == 0) {
            theme_only = "1";
        } else if (strcmp(arg, "--no-reload") == 0) {
            no_reload = "1";
        } else if (strcmp(arg, "--verbose") == 0) {
            verbose = 1;
        } else if (strcmp(arg, "--module") == 0) {
            module_mode = "1";
        } else if (strcmp(arg, "--list") == 0) {
            action = "list";
        } else if (strcmp(arg, "--list-themes") == 0) {
            action = "list-themes";
        } else if (strcmp(arg, "--list-modules") == 0) {
            action = "list-modules";
        } else if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            action = "usage";
        } else if (arg[0] == '-') {
            action = "error";
            action_arg = arg;
        } else {
            /* The leading space is part of OSR_POS; splitting it into
             * words later is what detects "only one rice may be given". */
            str_addc(&pos, ' ');
            str_addz(&pos, arg);
        }
    }

    a->user = user;
    a->theme = theme;
    a->module_mode = module_mode;
    a->theme_only = theme_only;
    a->no_reload = no_reload;
    a->action = action;
    a->action_arg = action_arg;
    a->verbose = verbose;
    a->pos = pos;
}

/* cmd_parse_args -- `install parse-args`: parse_args as shell assignments. */
static int cmd_parse_args(int argc, char **argv) {
    Args a;
    Str out;

    parse_args(&a, argc, argv);
    str_init(&out);
    sh_assign(&out, "OSR_ARG_USER", a.user);
    sh_assign(&out, "OSR_ARG_THEME", a.theme);
    sh_assign(&out, "OSR_MODULE_MODE", a.module_mode);
    sh_assign(&out, "OSR_THEME_ONLY", a.theme_only);
    sh_assign(&out, "OSR_NO_RELOAD", a.no_reload);
    sh_assign(&out, "OSR_POS", str_text(&a.pos));
    sh_assign(&out, "OSR_ACTION", a.action);
    sh_assign(&out, "OSR_ACTION_ARG", a.action_arg);
    if (a.verbose) str_addz(&out, "OSR_VERBOSE=1; export OSR_VERBOSE\n");
    out_flush(&out);
    str_freev(&out, &a.pos, (Str *)NULL);
    return 0;
}

/* ---------------------------------------------------------------------
 * the manifest
 * ------------------------------------------------------------------ */

/* read_manifest -- the rice.list reader: `#` starts a comment, each line is
 * trimmed, `require:` lines go to requires_ and every other non-empty line is
 * a module. A final line with no newline still counts. 0 when the file cannot
 * be opened. */
static int read_manifest(Str *modules, Str *requires_, const char *path) {
    /* Over 40 lines: a byte reader, then the trim and the line's kind. */
    FILE *fp;
    Str line;
    int c;
    int done = 0;

    fp = fopen(path, "rb");
    if (fp == NULL) return 0;

    str_init(&line);
    while (!done) {
        size_t start = 0;
        size_t end;
        const char *text;

        c = fgetc(fp);
        if (c == EOF) {
            done = 1;
            if (line.len == 0) break;
        } else if (c != '\n') {
            str_addc(&line, (char)c);
            continue;
        }

        if (line.len == 0) {
            str_reset(&line);
            continue;
        }
        for (end = 0; end < line.len && line.p[end] != '#'; end++) {
            /* scan */
        }
        line.len = end;
        line.p[end] = '\0';
        while (start < line.len && is_space(line.p[start])) start++;
        end = line.len;
        while (end > start && is_space(line.p[end - 1])) end--;
        line.p[end] = '\0';
        text = line.p + start;

        if (*text != '\0') {
            if (strncmp(text, "require:", 8) == 0) {
                str_addc(requires_, ' ');
                str_addz(requires_, text + 8);
            } else if (strncmp(text, "theme:", 6) == 0
                       || strncmp(text, "themes:", 7) == 0) {
                /* osr_rice_default_theme / osr_rice_themes read these */
            } else {
                str_addc(modules, ' ');
                str_addz(modules, text);
            }
        }
        str_reset(&line);
    }
    fclose(fp);
    str_free(&line);
    return 1;
}

/* cmd_manifest -- `install manifest`: OSR_MODULES and OSR_REQUIRES as shell
 * assignments; exit 1 when the file cannot be read. */
static int cmd_manifest(const char *path) {
    Str modules, requires_, out;

    str_initv(&modules, &requires_, (Str *)NULL);
    if (!read_manifest(&modules, &requires_, path)) {
        str_freev(&modules, &requires_, (Str *)NULL);
        return 1;
    }
    str_init(&out);
    sh_assign(&out, "OSR_MODULES", str_text(&modules));
    sh_assign(&out, "OSR_REQUIRES", str_text(&requires_));
    out_flush(&out);
    str_freev(&out, &modules, &requires_, (Str *)NULL);
    return 0;
}

/* count_words -- how many whitespace-separated words: the module count that
 * becomes OSR_STEP_TOTAL. */
static long count_words(const char *list) {
    const char *p = list;
    long n = 0;
    while (*p != '\0') {
        while (*p != '\0' && is_space(*p)) p++;
        if (*p == '\0') break;
        n++;
        while (*p != '\0' && !is_space(*p)) p++;
    }
    return n;
}

/* cmd_count -- `install count`: count_words of list, to stdout. */
static int cmd_count(const char *list) {
    printf("%ld\n", count_words(list));
    return 0;
}

/* split_words -- list's whitespace-separated words as a malloc'd,
 * NULL-terminated vector pointing into buf, which this fills (an initialised
 * Str); *count gets how many. Free the vector, then buf. */
static char **split_words(Str *buf, const char *list, size_t *count) {
    char **words;
    char *p;

    *count = 0;
    str_addz(buf, list);
    words = (char **)malloc((count_words(list) + 1) * sizeof *words);
    if (words == NULL) osr_die_oom();
    p = buf->p;
    while (p != NULL && *p != '\0') {
        while (*p != '\0' && is_space(*p)) *p++ = '\0';
        if (*p == '\0') break;
        words[(*count)++] = p;
        while (*p != '\0' && !is_space(*p)) p++;
    }
    words[*count] = NULL;
    return words;
}

/* ---------------------------------------------------------------------
 * the report lines
 * ------------------------------------------------------------------ */

/* info_line -- an [INFO] log line for msg, appended to out. */
static void info_line(Str *out, const char *msg) {
    log_line(out, "OSR_CYAN", "[INFO]", NULL, msg);
}

/* opt -- append lead, the variable and tail only when the variable is set and
 * non-empty, which is how every one of these lines drops the facets that were
 * not detected. */
static void opt(Str *s, const char *lead, const char *var, const char *tail) {
    const char *v = env_str(var, NULL);
    if (v == NULL) return;
    str_addzz(s, lead, v, tail, (const char *)NULL);
}

/* kernel_release -- `uname -r` on POSIX; on Windows the closest true statement
 * is the build number, which is the version everything else there is keyed on
 * and what a support answer asks for. Appended to out, nothing appended when
 * there is no answer. */
static void kernel_release(Str *out) {
#ifdef _WIN32
    str_addz(out, env_str("OSR_VERSION", ""));
#else
    struct utsname u;
    if (uname(&u) == 0) str_addz(out, u.release);
#endif
}

/* report_base -- the distro, package manager, kernel and user lines,
 * appended to out. */
static void report_base(Str *out) {
    Str l;

    str_init(&l);
    str_addzz(&l, "distro=", env_str("OSR_DISTRO", ""), (const char *)NULL);
    opt(&l, " version_id=", "OSR_VERSION_ID", "");
    opt(&l, " codename=", "OSR_CODENAME", "");
    opt(&l, " version=\"", "OSR_VERSION", "\"");
    info_line(out, str_text(&l));

    str_reset(&l);
    opt(&l, "id_like=\"", "OSR_ID_LIKE", "\" ");
    str_addzz(&l, "pkg=", env_str("OSR_PKG", ""),
              " init=", env_str("OSR_INIT", ""), (const char *)NULL);
    info_line(out, str_text(&l));

    str_reset(&l);
    str_addz(&l, "kernel=");
    kernel_release(&l);
    info_line(out, str_text(&l));

    str_setz(&l, "user=", env_str("OSR_USER", ""),
             " home=", env_str("OSR_HOME", ""), (const char *)NULL);
    info_line(out, str_text(&l));

    str_free(&l);
}

/* report_cpu -- the cpu line, appended to out: the model is optional, the
 * arch never is; threads only when SMT actually doubles them up ("cores=4
 * threads=4" is noise). */
static void report_cpu(Str *out) {
    Str hw;
    long cores = env_long("OSR_CPU_CORES", 0);
    long threads = env_long("OSR_CPU_THREADS", 0);

    str_init(&hw);
    opt(&hw, "cpu=", "OSR_CPU_MODEL", " ");
    str_addzz(&hw, "arch=", env_str("OSR_CPU_ARCH", ""), (const char *)NULL);
    if (cores > 0) {
        str_addz(&hw, " cores=");
        str_addl(&hw, cores);
    }
    if (threads > cores) {
        str_addz(&hw, " threads=");
        str_addl(&hw, threads);
    }
    if (strcmp(env_str("OSR_VIRT", ""), "none") != 0) {
        str_addzz(&hw, " virt=", env_str("OSR_VIRT", ""), (const char *)NULL);
    }
    info_line(out, str_text(&hw));
    str_free(&hw);
}

/* report_ram -- the ram line, appended to out; nothing when no RAM fact was
 * detected. */
static void report_ram(Str *out) {
    Str ram;
    long sticks = env_long("OSR_RAM_STICKS", 0);
    long channels = env_long("OSR_RAM_CHANNELS", 0);

    str_init(&ram);
    opt(&ram, "ram=", "OSR_RAM_TOTAL", "");
    if (env_str("OSR_RAM_TYPE", NULL) != NULL) {
        if (ram.len > 0) str_addc(&ram, ' ');
        str_addz(&ram, env_str("OSR_RAM_TYPE", ""));
    }
    if (env_str("OSR_RAM_SPEED", NULL) != NULL) {
        if (ram.len > 0) str_addc(&ram, ' ');
        str_addz(&ram, env_str("OSR_RAM_SPEED", ""));
    }
    if (sticks > 0) {
        str_addz(&ram, " sticks=");
        str_addl(&ram, sticks);
    }
    if (channels > 0) {
        str_addz(&ram, " channels=");
        str_addl(&ram, channels);
    }
    if (ram.len > 0) info_line(out, str_text(&ram));
    str_free(&ram);
}

/* report_accel -- the hwaccel line (gpu, npu), appended to out; nothing when
 * neither was detected. */
static void report_accel(Str *out) {
    Str accel;

    str_init(&accel);
    if (env_str("OSR_GPU_MODEL", NULL) != NULL) {
        str_addzz(&accel, "hwaccel: gpu=", env_str("OSR_GPU_MODEL", ""),
                  (const char *)NULL);
    } else if (env_str("OSR_GPU_VENDOR", NULL) != NULL) {
        str_addzz(&accel, "hwaccel: gpu=", env_str("OSR_GPU_VENDOR", ""),
                  (const char *)NULL);
    }
    if (env_str("OSR_NPU_VENDOR", NULL) != NULL) {
        str_addz(&accel, accel.len > 0 ? " npu=" : "hwaccel: npu=");
        str_addz(&accel, env_str("OSR_NPU_VENDOR", ""));
    }
    if (accel.len > 0) info_line(out, str_text(&accel));
    str_free(&accel);
}

/* report_hw -- the cpu, ram and hwaccel lines, appended to out. */
static void report_hw(Str *out) {
    report_cpu(out);
    report_ram(out);
    report_accel(out);
}

/* cmd_report -- `install report base|hw` to stdout; exit 2 for anything
 * else. */
static int cmd_report(const char *which) {
    Str out;
    str_init(&out);
    if (strcmp(which, "base") == 0)
        report_base(&out);
    else if (strcmp(which, "hw") == 0)
        report_hw(&out);
    else {
        str_free(&out);
        return 2;
    }
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* final_line -- the closing [DONE] line: which one depends on how the run
 * was started, and `switch` is install with a different sentence (§6). */
static void final_line(const char *module_mode, const char *modules,
                       const char *mode, const char *rice) {
    Str out;
    Str l;

    str_init(&l);
    if (module_mode[0] != '\0') {
        str_addzz(&l, "module(s) installed:", modules, (const char *)NULL);
    } else if (strcmp(mode, "switch") == 0) {
        str_addzz(&l, "switched to rice '", rice,
                  "' (packages accreted, theme layers replaced)",
                  (const char *)NULL);
    } else {
        str_addzz(&l, "rice '", rice, "' installed", (const char *)NULL);
    }

    str_init(&out);
    if (!osr_board_end(str_text(&l))) {
        log_line(&out, "OSR_GREEN", "[DONE]", NULL, str_text(&l));
        out_flush(&out);
    }
    str_freev(&out, &l, (Str *)NULL);
}

/* --- the runner ---------------------------------------------------------- */

/* list_themes -- a query into the theme manifests, not a directory scan: a
 * theme is a dir with a theme.list, and the line carries its description. */
static void list_themes(void) {
    Str all;
    size_t pos = 0;
    Line line;

    str_init(&all);
    osr_theme_list(&all);
    while (next_line(str_text(&all), all.len, &pos, &line)) {
        Str name, desc, out;
        size_t pad;
        if (line.len == 0) continue;
        str_initv(&name, &desc, &out, (Str *)NULL);
        str_add(&name, line.start, line.len);
        osr_theme_meta(&desc, str_text(&name), "description");
        str_addzz(&out, "  ", str_text(&name), (const char *)NULL);
        for (pad = name.len; pad < 12; pad++) str_addc(&out, ' '); /* %-12s */
        str_addc(&out, ' ');
        str_addzz(&out, str_text(&desc), "\n", (const char *)NULL);
        out_flush(&out);
        str_freev(&name, &desc, &out, (Str *)NULL);
    }
    str_free(&all);
}

#ifdef _WIN32

/* privilege_warmup -- take the one UAC prompt this run needs before any work
 * (§8): relaunch elevated (lib/elevate.h) when a module in the list needs
 * Administrator. Called first with NULL, before the list is known, which is a
 * no-op here. A declined prompt is not fatal: the per-user routes (scoop, a
 * source: builder under %LOCALAPPDATA%) still work. */
static void privilege_warmup(const char *modules) {
    char **names;
    size_t count;
    Str copy;

    if (modules == NULL) return;
    if (osr_is_admin()) return;

    /* Ask the map, not a guess: elevation is needed only when a package's
     * manager is missing and its installer is machine-wide, or when a source:
     * builder declares that its recipe ends in one. */
    str_init(&copy);
    names = split_words(&copy, modules, &count);
    if (count > 0 && osr_pkg_needs_admin(names, (int)count)) {
        osr_elevate_now("some packages need a package manager that only an "
                        "Administrator can install.");
    }
    free(names);
    str_free(&copy);
}

#else /* !_WIN32 */

/* sudo_keeper -- the forked child that keeps the sudo ticket warm: re-stamps
 * it every minute and exits once its parent, the run, is gone. Never
 * returns. */
static void sudo_keeper(void) {
    pid_t parent = getppid();
    char *keep[4];
    int devnull;

    /* Off the controlling terminal: the keeper's sudo opens /dev/tty and
     * saves/restores its termios, and doing that while the run prints leaves
     * the tty mid-change, so log lines come out stair-stepped (LF with no
     * CR). setsid drops the tty, and stdin is /dev/null so sudo cannot reach
     * one anyway. */
    setsid();
    devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, 0);
        dup2(devnull, 1);
        dup2(devnull, 2);
        if (devnull > 2) close(devnull);
    }
    keep[0] = (char *)"sudo";
    keep[1] = (char *)"-n";
    keep[2] = (char *)"true";
    keep[3] = NULL;
    /* Polled once a second, not slept a minute: a keeper that sleeps through
     * the run's end holds a live ticket for up to a minute after it. */
    for (;;) {
        int i;
        (void)osr_run_quiet(keep);
        for (i = 0; i < 60; i++) {
            sleep(1);
            if (kill(parent, 0) != 0) _exit(0);
        }
    }
}

/* privilege_warmup -- warm a sudo ticket once, before any work, so no step
 * prompts mid-loop (§8), and keep it warm for the run. Every step still runs
 * as the user and escalates per command, so the module list is ignored and
 * only the first call acts. Best-effort: a declined prompt leaves the steps
 * to escalate lazily. */
static void privilege_warmup(const char *modules) {
    static int warmed = 0;
    char *argv[3];

    (void)modules;
    if (warmed) return;
    warmed = 1;
    if (geteuid() == 0 || !osr_have_cmd("sudo") || !isatty(0)) return;
    argv[0] = (char *)"sudo";
    argv[1] = (char *)"-v";
    argv[2] = NULL;
    if (osr_run_quiet(argv) != 0) return;
    if (osr_fork() == 0) sudo_keeper();
}

#endif /* _WIN32 */

/* ram_retry -- the RAM line needs DMI (type/speed/slots) and DMI needs root, so
 * the probe is re-run after the sudo warm-up. Only worth installing dmidecode
 * where SMBIOS exists at all: the entry point is present-but-unreadable for
 * non-root, and most ARM SoCs have no DMI tables. */
static void ram_retry(void) {
#ifdef _WIN32
    /* GlobalMemoryStatusEx needs no privilege and there is nothing to re-ask
     * once a prompt has been answered. The stick/type/speed detail would come
     * from SMBIOS, which nothing here reads yet. */
    return;
#else
    static const char *const dmi[] = { "dmidecode", NULL };

    if (env_long("OSR_RAM_STICKS", 0) != 0) return;
    if (!osr_have_cmd("dmidecode")
        && file_exists("/sys/firmware/dmi/tables/smbios_entry_point")) {
        /* Forked: a failed install (no perms, no net) must not abort the run;
         * the RAM line just degrades to the size from /proc/meminfo. */
        pid_t pid = osr_fork();
        if (pid == 0) _exit(osr_pkg_install(dmi) ? 0 : 1);
        if (pid > 0) (void)osr_wait(pid);
    }
    osr_detect_export("ram");
#endif
}

/* run_one -- one manifest entry. A failing module ends the run, silently:
 * the module has already said why, and a half-applied mutation is not
 * something to limp on from. */
static void run_one(const char *mod, long *n) {
    Str msg;

    *n += 1;
    {
        char num[32];
        sprintf(num, "%ld", *n);
        osr_setenv("OSR_STEP_N", num);
    }
    if (!osr_board_module(*n, mod)) {
        str_init(&msg);
        str_addzz(&msg, "module: ", mod, (const char *)NULL);
        osr_log_step(str_text(&msg));
        str_free(&msg);
    }

    if (!osr_module_has(mod)) osr_die("module not found: %s", mod);
    running_mod = mod;
    if (!osr_module_run(mod, 0)) exit(1);
    running_mod = NULL;
}

/* stopped_hint -- atexit: after a module's own error, say where the run
 * stopped, where the full log is, and that running it again is safe (§2).
 * A module dies in this process, so the runner gets no other say. The pid
 * check keeps a forked step child, which inherits the handler, quiet. */
static void stopped_hint(void) {
    char prefix[48];
    Str msg;

    if (running_mod == NULL || osr_pid() != running_pid) return;
    str_init(&msg);
    str_addzz(&msg, "stopped at ", osr_step_prefix(prefix, sizeof(prefix)),
              "module ", running_mod,
              "; full log: ", env_str("OSR_LOG", "unknown"),
              (const char *)NULL);
    osr_error_line(str_text(&msg));
    osr_info("fix the cause, then run the same command again: it is safe "
             "to rerun");
    str_free(&msg);
}

/* each_word -- fn on each whitespace-separated word of list. */
static void each_word(const char *list, void (*fn)(const char *, void *),
                      void *ctx) {
    const char *p = list;
    while (*p != '\0') {
        const char *start;
        Str w;
        while (*p != '\0' && is_space(*p)) p++;
        start = p;
        while (*p != '\0' && !is_space(*p)) p++;
        if (p == start) break;
        str_init(&w);
        str_add(&w, start, (size_t)(p - start));
        fn(str_text(&w), ctx);
        str_free(&w);
    }
}

/* check_module_name -- die on a name the registry does not have. */
static void check_module_name(const char *m, void *ctx) {
    (void)ctx;
    if (!osr_module_has(m))
        osr_die("module not found: %s (try --list-modules)", m);
}

/* any_themable -- set the int at ctx when module m reads the theme. */
static void any_themable(const char *m, void *ctx) {
    if (osr_module_themable(m)) *(int *)ctx = 1;
}

/* run_word -- run_one for each_word, the step counter at ctx. */
static void run_word(const char *m, void *ctx) { run_one(m, (long *)ctx); }

/* one_rice -- the rice name into the Str at ctx; dies on a second one. */
static void one_rice(const char *p, void *ctx) {
    Str *rice = (Str *)ctx;
    if (rice->len > 0)
        osr_die("only one rice may be given (got '%s' and '%s')",
                str_text(rice), p);
    str_addz(rice, p);
}

#ifndef _WIN32
/* install_self_shim -- put `osr` itself on PATH, for the callers that name
 * it bare with no login shell to find it: i3 bindings, the picker's actions,
 * .desktop entries. Without it they die with
 *
 *     proteus: osr: No such file or directory (os error 2)
 *
 * which looks like a broken keybinding. A shim, not a symlink: the launcher
 * resolves the tree from `dirname $0`, and a symlink's $0 has no lib/ beside
 * it, which reads as "detached" and clones a second copy of the repo. In
 * /usr/local/bin, on every PATH whether or not os-rice owns the shell
 * (~/.local/bin is there only through the zsh and xprofile layers), as i3.c
 * does for osr-term; $PREFIX/bin on Termux. Rewritten every run (§5): it
 * holds the checkout's path. Windows needs none: osr.ps1/osr.bat are its
 * front end, and lib/build_win.c puts a built binary's directory on PATH. */
static void install_self_shim(void) {
    Str launcher, dst, text;
    int termux = osr_on_termux();

    str_initv(&launcher, &dst, &text, (Str *)NULL);
    str_addzz(&launcher, osr_mod_root(), "/osr", (const char *)NULL);
    /* No launcher in the tree: a test sandbox, or the tree a released binary
     * cloned for its files. Neither has a script worth pointing a shim at. */
    if (!file_exists(str_text(&launcher))) goto out;

    if (termux)
        str_addzz(&dst, env_str("PREFIX", "/data/data/com.termux/files/usr"),
                  "/bin/osr", (const char *)NULL);
    else
        str_addz(&dst, "/usr/local/bin/osr");

    str_addzz(
        &text,
        "#!/bin/sh\n"
        "# Generated by os-rice - do not edit, every install rewrites it.\n"
        "# `osr` on PATH for the callers that have no login shell to find it\n"
        "# with: i3 bindings, proteus, .desktop files. Edit the checkout.\n"
        "exec \"",
        str_text(&launcher), "\" \"$@\"\n", (const char *)NULL);

    /* Termux is one uid with no root at all; everywhere else this is a system
     * path, so it is written as root and owned by root - a shim on every
     * user's PATH that any user could rewrite is a privilege escalation. */
    if (termux) {
        if (osr_write_user(str_text(&dst), str_text(&text)))
            (void)osr_chmod("0755", str_text(&dst), 0);
    } else if (osr_write_root(str_text(&dst), str_text(&text))) {
        (void)osr_chmod("0755", str_text(&dst), 1);
    }

out:
    str_freev(&launcher, &dst, &text, (Str *)NULL);
}
#endif

/* run_action -- 1 when the action ended the run before any work. */
static int run_action(const Args *a) {
    if (strcmp(a->action, "usage") == 0) {
        cmd_usage();
        return 1;
    }
    if (strcmp(a->action, "list") == 0) {
        printf("Available rices:\n");
        list_dir("rices", "rice.list");
        return 1;
    }
    if (strcmp(a->action, "list-themes") == 0) {
        printf("Available themes:\n");
        list_themes();
        return 1;
    }
    if (strcmp(a->action, "list-modules") == 0) {
        printf("Available modules:\n");
        cmd_list_modules();
        return 1;
    }
    if (strcmp(a->action, "error") == 0)
        osr_die("unknown option: %s", a->action_arg);
    if (strcmp(a->action, "missing-arg") == 0) osr_die("%s", a->action_arg);
    return 0;
}

/* run_theme_only -- the hotkey path (§6a). Everything cmd_run does after it,
 * the hardware report, the sudo warm-up, the DMI probe that may INSTALL
 * dmidecode, exists to make package decisions. A theme apply makes none, and
 * it runs from a key press with no terminal attached, so it must not touch a
 * package manager, prompt for a password, or take a second. */
static void run_theme_only(const Args *a) {
    Str msg;

    (void)osr_apply_theme(a->theme);
    if (a->no_reload[0] == '\0') osr_reload_all();

    str_init(&msg);
    str_addzz(&msg, "theme '", env_str("OSR_THEME", ""), "' applied",
              (const char *)NULL);
    osr_success_line(str_text(&msg));
    str_free(&msg);
}

/* report_facts -- the detected facts, one line each, only the facets that
 * were detected (VERSION_ID drops out on a rolling release). On POSIX the
 * sudo ticket is warmed before the DMI probe, which needs root, so the run
 * prompts once. Windows cannot answer yet: see the second privilege_warmup
 * call, after the manifest resolves. */
static void report_facts(void) {
    (void)cmd_report("base");
    privilege_warmup(NULL);
    ram_retry();
    (void)cmd_report("hw");
}

/* module_theme -- resolve the theme of a --module run: an explicit --theme
 * whatever the module set, else, when a module reads the theme, the one this
 * box was last painted with (the picker's answer, so no second question), else
 * the picker. A recorded theme no longer in themes/ falls back to asking, so
 * this is a directory test, not osr_theme_exists, which is fatal on a miss.
 * With no themable module and no --theme the run paints nothing. */
static void module_theme(const Args *a, int themable) {
    Str want;

    str_init(&want);
    str_addz(&want, a->theme);
    if (want.len == 0) {
        Str dir;
        osr_state_get(&want, "theme");
        str_init(&dir);
        str_addzz(&dir, osr_mod_root(), "/themes/", str_text(&want),
                  (const char *)NULL);
        if (want.len == 0 || !dir_exists(str_text(&dir))) str_reset(&want);
        str_free(&dir);
    }
    if (a->theme[0] != '\0' || themable)
        osr_resolve_theme(str_text(&want));
    else
        osr_unset_theme();
    str_free(&want);
}

/* resolve_modules -- a --module run's positionals into modules, each checked
 * against the registry, and the run's theme. Dies on none or an unknown one. */
static void resolve_modules(const Args *a, Str *modules) {
    int themable = 0;

    str_addz(modules, str_text(&a->pos));
    if (count_words(str_text(modules)) == 0) {
        usage_to(stderr);
        osr_die("no module specified");
    }
    each_word(str_text(modules), check_module_name, NULL);

    /* A standalone module still gets theme-owned 90-* layers, but only where a
     * theme has anywhere to land: `osr module benchmark` installs stress-ng
     * and reads no theme file at any point, so a picker in front of it would
     * ask a question whose answer is then discarded. */
    each_word(str_text(modules), any_themable, &themable);
    module_theme(a, themable);
}

/* check_requires -- the preconditions (§10 Tier 1): fail clean before any
 * mutation if the host cannot run this rice. Runs on switch too: you cannot
 * switch into a rice the hardware cannot support. The vector is sized from
 * the manifest itself so a rice with any number of predicates is checked in
 * full: a truncated list would pass a host the dropped predicate rules out. */
static void check_requires(const char *requires_) {
    char **want_list;
    size_t count;
    Str copy;

    str_init(&copy);
    want_list = split_words(&copy, requires_, &count);
    if (count > 0) osr_preflight((const char *const *)want_list);
    free(want_list);
    str_free(&copy);
}

/* resolve_rice -- the one positional as the rice: its name into rice, its
 * manifest's modules and require: lines into modules and requires_, the
 * run's theme resolved and the preconditions checked. Dies on a bad rice. */
static void resolve_rice(const Args *a, Str *modules, Str *requires_,
                         Str *rice) {
    Str list, want;

    each_word(str_text(&a->pos), one_rice, rice);
    if (rice->len == 0) {
        usage_to(stderr);
        osr_die("no rice specified");
    }
    str_init(&list);
    str_addzz(&list, osr_mod_root(), "/rices/", str_text(rice),
              (const char *)NULL);
    osr_setenv("OSR_RICE_DIR", str_text(&list));
    str_addz(&list, "/rice.list");
    if (!file_exists(str_text(&list)))
        osr_die("rice not found: %s (try --list)", str_text(rice));
    osr_setenv("OSR_RICE", str_text(rice));
    if (!read_manifest(modules, requires_, str_text(&list)))
        osr_die("rice not found: %s (try --list)", str_text(rice));
    str_free(&list);

    /* The theme that owns this run's 90-* layers: --theme wins, else the
     * manifest's `theme:`, else the default. Overriding it is supported on
     * purpose: a rice is a package set, and any theme paints any of them. */
    str_init(&want);
    str_addz(&want, a->theme);
    if (want.len == 0) osr_rice_default_theme(&want, str_text(rice));
    if (want.len == 0) str_addz(&want, env_str("OSR_DEFAULT_THEME", "xin"));
    osr_resolve_theme(str_text(&want));
    str_free(&want);

    if (requires_->len > 0) check_requires(str_text(requires_));
}

/* run_modules -- every module in the list, counted as steps 1..n, under the
 * board titled title when the output is live. */
static void run_modules(const char *modules, const char *title) {
    long n = 0;
    long total = count_words(modules);
    char num[32];

    sprintf(num, "%ld", total);
    osr_setenv("OSR_STEP_TOTAL", num);
    osr_setenv("OSR_STEP_N", "0");
    running_pid = osr_pid();
    atexit(stopped_hint);
    /* After stopped_hint: exit handlers run last-registered first, and the
     * board must be down before the hint prints. */
    (void)osr_board_begin(title, total);
    each_word(modules, run_word, &n);
}

/* finish_rice -- after a rice run only. The `config:` dirs come from the
 * THEME's manifest, not the rice's: they are appearance (GTK colors,
 * xsettingsd, fontconfig) and must travel with the theme onto whichever rice
 * it is applied to. */
static void finish_rice(const char *rice) {
    char stamp[32];

    (void)osr_apply_theme_configs();
    (void)osr_apply_wallpaper();

    /* `rice` is what makes a later `osr theme` cheap AND correct: it narrows
     * the layer set to this manifest's modules, so a theme switch never writes
     * configs for programs this rice never installed. */
    (void)osr_state_set("rice", rice);
    (void)osr_state_set("theme", env_str("OSR_THEME", ""));
    sprintf(stamp, "%ld", (long)time(NULL));
    (void)osr_state_set("applied", stamp);
}

/* cmd_run -- `install run`: the whole installer. Returns 0; a failure dies. */
static int cmd_run(int argc, char **argv) {
    /* Over 40 lines: the installer, step by step in run order. */
    Args a;
    Str modules, requires_, rice;

    parse_args(&a, argc, argv);
    if (a.verbose) osr_setenv("OSR_VERBOSE", "1");
    if (run_action(&a)) return 0;

    osr_detect_export("all");
    osr_resolve_user(a.user);
    if (a.theme_only[0] != '\0') {
        run_theme_only(&a);
        str_free(&a.pos);
        return 0;
    }
    report_facts();

    str_initv(&modules, &requires_, &rice, (Str *)NULL);
    if (a.module_mode[0] != '\0')
        resolve_modules(&a, &modules);
    else
        resolve_rice(&a, &modules, &requires_, &rice);

    /* Windows: now that the module list is known, ask the map whether any of
     * it needs Administrator, and if so take the one UAC prompt before any
     * work starts. On POSIX the sudo ticket from report_facts covers it. */
    privilege_warmup(str_text(&modules));

    /* `osr` on PATH, before the modules run: a module (or a config layer one
     * of them writes) that names the command gets one that resolves. */
#ifndef _WIN32
    install_self_shim();
#endif

    {
        Str title;
        str_init(&title);
        if (a.module_mode[0] != '\0')
            str_addz(&title, "Installing modules");
        else
            str_addzz(&title,
                      strcmp(env_str("OSR_MODE", "install"), "switch") == 0
                          ? "Switching to rice '"
                          : "Ricing '",
                      str_text(&rice), "'", (const char *)NULL);
        run_modules(str_text(&modules), str_text(&title));
        str_free(&title);
    }
    if (a.module_mode[0] == '\0') finish_rice(str_text(&rice));

    final_line(a.module_mode, str_text(&modules),
               env_str("OSR_MODE", "install"), str_text(&rice));
    str_freev(&modules, &requires_, &rice, &a.pos, (Str *)NULL);
    return 0;
}

/* usage_err -- the `osr install` help, to stderr. Returns 2. */
static int usage_err(void) {
    fputs("usage: osr install <subcommand> [args]\n\n", stderr);
    fputs("  usage                        the install.sh help text\n", stderr);
    fputs("  list-rices | list-modules    the two directory listings\n",
          stderr);
    fputs("  parse-args <argv...>         option loop -> shell assignments\n",
          stderr);
    fputs(
        "  manifest <rice.list>         manifest parser -> shell assignments\n",
        stderr);
    fputs("  count <list>                 how many modules (the step total)\n",
          stderr);
    fputs("  report base | hw             the detected-facts lines\n", stderr);
    fputs("  final <mode> <mods> <verb> <rice>   the closing [DONE] line\n",
          stderr);
    fputs("  run <argv...>                the whole installer (install.sh)\n",
          stderr);
    return 2;
}

int osr_install_main(int argc, char **argv) {
    if (argc < 2) return usage_err();

    if (strcmp(argv[1], "usage") == 0) {
        cmd_usage();
        return 0;
    }
    if (strcmp(argv[1], "list-rices") == 0) {
        list_dir("rices", "rice.list");
        return 0;
    }
    if (strcmp(argv[1], "list-modules") == 0) {
        cmd_list_modules();
        return 0;
    }
    if (strcmp(argv[1], "parse-args") == 0)
        return cmd_parse_args(argc - 2, argv + 2);
    if (strcmp(argv[1], "manifest") == 0 && argc == 3)
        return cmd_manifest(argv[2]);
    if (strcmp(argv[1], "count") == 0 && argc == 3) return cmd_count(argv[2]);
    if (strcmp(argv[1], "report") == 0 && argc == 3) return cmd_report(argv[2]);
    if (strcmp(argv[1], "final") == 0 && argc == 6) {
        final_line(argv[2], argv[3], argv[4], argv[5]);
        return 0;
    }
    if (strcmp(argv[1], "run") == 0) return cmd_run(argc - 2, argv + 2);
    return usage_err();
}
