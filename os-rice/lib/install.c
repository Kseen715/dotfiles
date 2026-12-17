/* lib/install.c -- the C behind install.sh: everything the runner does
 * that is text rather than orchestration.
 *
 * install.sh cannot become a C program yet, and pretending otherwise would
 * be the wrong slice: its middle is a sequence of calls into shell libraries
 * (osr_detect, osr_resolve_user, osr_apply_theme, pkg_install) and its module
 * loop SOURCES each module, which is shell by definition. What it also does,
 * and what lives here now, is decide and print:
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
 *
 * The report and final lines are printed as lib/log.sh's info()/success()
 * would print them (common.h's log_line), not handed back to the shell,
 * so the palette and the `%-8s` tag stay in exactly one implementation.
 *
 * What the runner must do with an option loop and a manifest is stated in
 * test/unit_c/install_test.c. One place where it deliberately improves on the
 * sh original is documented at cmd_parse_args.
 *
 * ONE RUNNER, on both systems. Three of its steps have no counterpart off
 * POSIX and say so where they are: the sudo warm-up (which is really "ask for
 * the one privilege prompt this run needs, up front" -- the same intent, a
 * different mechanism, see privilege_warmup), the DMI re-probe (DMI is a
 * Linux-side reading of SMBIOS), and the `.sh` coexistence path (a shell
 * module is a POSIX thing).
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

#include <time.h>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ---------------------------------------------------------------------
 * the two listings
 * ------------------------------------------------------------------ */

/* osr_root -- $OSR_ROOT, which install.sh resolves from its own $0 and
 * exports before anything else happens. */
static const char *osr_root(void) { return env_str("OSR_ROOT", "."); }

/* list_dir -- the shared shape of list_rices/list_modules:
 *
 *     for f in the entries of "$OSR_ROOT"/<dir>; do
 *         [ -f <marker> ] || continue
 *         printf '  %s\n' <name>
 *     done
 *
 * osr_list_dir is what the shell's glob was: sorted, dotfiles skipped, and
 * empty rather than an error when the directory is not there -- which is what
 * GLOB_NOCHECK plus the marker test amounted to.
 */
static void list_dir(const char *dir, const char *marker,
                     const char *strip_suffix) {
    Str path, names, out;
    size_t pos = 0;
    Line line;

    str_init(&path);
    str_addzz(&path, osr_root(), "/", dir, (const char *)NULL);

    str_init(&names);
    osr_list_dir(&names, str_text(&path), marker, strip_suffix);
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

/* collect_dir -- list_dir's names, into out instead of stdout. */
static void collect_dir(Str *out, const char *dir, const char *strip_suffix) {
    Str path;

    str_init(&path);
    str_addzz(&path, osr_root(), "/", dir, (const char *)NULL);
    osr_list_dir(out, str_text(&path), NULL, strip_suffix);
    str_free(&path);
}

static int by_name(const void *a, const void *b) {
    return strcoll(*(const char *const *)a, *(const char *const *)b);
}

/* cmd_list_modules -- both kinds in one alphabetical list: the shell scripts
 * under modules/ and the C ones the core implements (lib/modules.c). A rice
 * never says which kind it wants, so neither does the listing. */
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
    collect_dir(&all, "modules", ".sh");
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
 * end in "you did not say what to install" send it to stderr instead, which is
 * what install.sh's `usage >&2` did. */
static void cmd_usage(void) { usage_to(stdout); }

/* ---------------------------------------------------------------------
 * the option loop
 * ------------------------------------------------------------------ */

/* cmd_parse_args -- install.sh's `while [ $# -gt 0 ]` loop, printing the
 * variables it set for the shell to eval. Options that ended the run there
 * (--list, --help, an unknown flag) come back as OSR_ACTION, because those
 * paths call into shell libraries (list_themes) or must exit the shell.
 *
 * ONE DELIBERATE DIFFERENCE from the sh original: an option missing its
 * operand was `${2:?--user needs a name}`, whose diagnostic is the SHELL's
 * ("install.sh: 85: 2: --user needs a name", exit 2) and differs between
 * dash and bash anyway. It now comes back as OSR_ACTION=missing-arg and
 * install.sh reports it through error(), like every other bad-input case:
 * "[ERROR] --user needs a name", exit 1.
 */
/* Args -- what the option loop decided. `action` is set only for the paths that
 * end the run right there (a listing, the help, a bad option); everything else
 * leaves it empty and the run continues with the rest of the fields. */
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

static void parse_args(Args *a, int argc, char **argv) {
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
            /* OSR_POS="$OSR_POS $1" -- the leading space is part of it, and
             * the field splitting of the result is what makes "only one
             * rice may be given" detectable later. */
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

/* cmd_manifest -- the rice.list reader:
 *
 *     _line=${_line%%#*}                        strip comments
 *     _line=$(printf %s "$_line" | sed <trim [[:space:]] both ends>)
 *     [ -n "$_line" ] || continue
 *     require:*  -> OSR_REQUIRES
 *     theme:* / themes:*  -> ignored here (lib/theme.sh reads them)
 *     *          -> OSR_MODULES
 *
 * The `|| [ -n "$_line" ]` on the read loop means a final line with no
 * newline still counts; so does it here.
 */
static int read_manifest(Str *modules, Str *requires_, const char *path) {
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
            /* a blank line: nothing to strip, nothing to dispatch */
            str_reset(&line);
            continue;
        }
        /* ${_line%%#*} */
        for (end = 0; end < line.len && line.p[end] != '#'; end++) {
            /* scan */
        }
        line.len = end;
        line.p[end] = '\0';
        /* trim */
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

/* cmd_count -- `for _m in $LIST; do n=$((n+1)); done`: the module count that
 * becomes OSR_STEP_TOTAL, i.e. field splitting on IFS whitespace. */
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

static int cmd_count(const char *list) {
    printf("%ld\n", count_words(list));
    return 0;
}

/* ---------------------------------------------------------------------
 * the report lines
 * ------------------------------------------------------------------ */

static void info_line(Str *out, const char *msg) {
    log_line(out, "OSR_CYAN", "[INFO]", NULL, msg);
}

/* opt -- `${VAR:+ prefix$VAR suffix}`: append only when the variable is set
 * and non-empty, which is how every one of these lines drops the facets
 * that were not detected (§7). */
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
    kernel_release(&l); /* sh: $(uname -r) */
    info_line(out, str_text(&l));

    str_setz(&l, "user=", env_str("OSR_USER", ""),
             " home=", env_str("OSR_HOME", ""), (const char *)NULL);
    info_line(out, str_text(&l));

    str_free(&l);
}

static void report_hw(Str *out) {
    Str hw;
    Str ram;
    Str accel;
    long cores = env_long("OSR_CPU_CORES", 0);
    long threads = env_long("OSR_CPU_THREADS", 0);
    long sticks = env_long("OSR_RAM_STICKS", 0);
    long channels = env_long("OSR_RAM_CHANNELS", 0);

    /* cpu: the model is optional, the arch never is; threads only when SMT
     * actually doubles them up ("cores=4 threads=4" is noise). */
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

    str_init(&accel);
    if (env_str("OSR_GPU_MODEL", NULL) != NULL) {
        str_addzz(&accel, "gpu=", env_str("OSR_GPU_MODEL", ""),
                  (const char *)NULL);
    } else if (env_str("OSR_GPU_VENDOR", NULL) != NULL) {
        str_addzz(&accel, "gpu=", env_str("OSR_GPU_VENDOR", ""),
                  (const char *)NULL);
    }
    if (env_str("OSR_NPU_VENDOR", NULL) != NULL) {
        if (accel.len > 0) str_addc(&accel, ' ');
        str_addzz(&accel, "npu=", env_str("OSR_NPU_VENDOR", ""),
                  (const char *)NULL);
    }
    if (accel.len > 0) {
        Str line;
        str_init(&line);
        str_addz(&line, "hwaccel: ");
        str_add(&line, str_text(&accel), accel.len);
        info_line(out, str_text(&line));
        str_free(&line);
    }
    str_free(&accel);
}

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

/* cmd_final -- the closing success() line: which one depends on how the run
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
    log_line(&out, "OSR_GREEN", "[DONE]", NULL, str_text(&l));
    out_flush(&out);
    str_freev(&out, &l, (Str *)NULL);
}

static int cmd_final(const char *module_mode, const char *modules,
                     const char *mode, const char *rice) {
    final_line(module_mode, modules, mode, rice);
    return 0;
}

/* ---------------------------------------------------------------------
 * the runner
 *
 * install.sh's body. It stayed shell for one reason -- it SOURCED each module,
 * and only a shell can source a shell script into itself. No module is a shell
 * script any more (§11a), so the orchestration comes here and install.sh
 * becomes what `osr` already is: a line that execs the core.
 *
 * The two tiers still coexist by contract: a `.sh` module that appears again is
 * run, by handing it to a shell.
 *
 * What it does NOT get any more is os-rice's own verbs. `pkg_install`,
 * `install_layer` and the rest were shell functions in lib's *.sh; they are C
 * functions now, and there are no .sh libs left to source. So a shell module
 * runs with the facts in its environment (every OSR_* variable the runner
 * exported) and plain sh -- which is enough for a one-off local module, and is
 * not enough to write a real one. A module that needs the verbs is written in
 * C, registered in lib/modules.c, and that is the supported way.
 * ------------------------------------------------------------------ */

/* list_themes -- the one listing that was never in the core: it is a query into
 * the theme manifests, not a directory scan (a theme is a dir with a
 * theme.list, and the line carries its description). */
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

/* privilege_warmup -- ask for whatever privilege this run needs ONCE, before
 * any work, so that no step prompts mid-loop (section 7).
 *
 * The same intent on both systems, two mechanisms, because the two systems
 * grant privilege differently. POSIX warms a sudo CREDENTIAL and keeps it
 * warm, while every step still runs as the user and escalates per command.
 * Windows has no credential to warm: privilege belongs to the process, so the
 * equivalent is to relaunch this run elevated (lib/elevate.h) -- once, up
 * front, and only when something actually needs it.
 *
 * Best-effort on both. A declined prompt is not fatal: on POSIX the steps
 * escalate lazily through as_root anyway, and on Windows the per-user routes
 * (scoop, a source: builder writing under %LOCALAPPDATA%) still work.
 */
#ifdef _WIN32

static void privilege_warmup(const char *modules) {
    char **names;
    size_t count = 0;
    Str copy;
    char *p;

    /* Called once before anything is known and once with the resolved module
     * list; only the second call can be answered here, because whether this
     * run needs Administrator is a question about the packages it is going to
     * install and nothing else. */
    if (modules == NULL) return;
    if (osr_is_admin()) return;

    /* Ask the map, not a guess: elevation is needed only when a package's
     * manager is missing and its installer is machine-wide, or when a source:
     * builder declares that its recipe ends in one. */
    str_init(&copy);
    str_addz(&copy, modules);
    names = (char **)malloc((count_words(modules) + 1) * sizeof *names);
    if (names == NULL) osr_die_oom();
    p = copy.p;
    while (*p != '\0') {
        while (*p != '\0' && is_space(*p)) *p++ = '\0';
        if (*p == '\0') break;
        names[count++] = p;
        while (*p != '\0' && !is_space(*p)) p++;
    }
    names[count] = NULL;

    if (count > 0 && osr_pkg_needs_admin(names, (int)count)) {
        osr_elevate_now("some packages need a package manager that only an "
                        "Administrator can install.");
    }
    free(names);
    str_free(&copy);
}

#else /* !_WIN32 */

static void privilege_warmup(const char *modules) {
    static int warmed = 0;
    char *argv[3];
    pid_t keeper;

    /* The ticket covers every later escalation whatever the module list is, so
     * the first call is the one that matters and the second is a no-op. */
    (void)modules;
    if (warmed) return;
    warmed = 1;
    if (geteuid() == 0 || !osr_have_cmd("sudo") || !isatty(0)) return;
    argv[0] = (char *)"sudo";
    argv[1] = (char *)"-v";
    argv[2] = NULL;
    if (osr_run_quiet(argv) != 0) return;

    /* The keep-alive: re-stamp the ticket every minute, and exit with the run.
     * Detached so it cannot hold the terminal, and it dies when its parent
     * does -- kill(0) is how the shell version noticed. */
    fflush(stdout);
    keeper = fork();
    if (keeper != 0) return;
    {
        pid_t parent = getppid();
        char *keep[4];
        int devnull;
        /* Off the controlling terminal, for real: the keeper's `sudo` opens
         * /dev/tty and saves/restores its termios, and doing that while the
         * run is printing leaves the tty mid-change -- log lines then come
         * out stair-stepped (LF with no CR). setsid drops the tty, and stdin
         * goes to /dev/null so sudo cannot reach one anyway. */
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
        /* Polled once a second rather than slept a whole minute: the ticket
         * only needs re-stamping every 60s, but the parent's death has to be
         * noticed promptly -- a keeper that sleeps through it holds a live
         * sudo ticket for up to a minute after the run it belonged to is
         * gone, and re-stamps it once more before finding out. */
        for (;;) {
            int i;
            (void)osr_run_quiet(keep);
            for (i = 0; i < 60; i++) {
                sleep(1);
                if (kill(parent, 0) != 0) _exit(0);
            }
        }
    }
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
        /* Forked: a failed install (no perms, no net) must not abort the run --
         * the RAM line just degrades to the size from /proc/meminfo. */
        pid_t pid;
        fflush(stdout);
        pid = fork();
        if (pid == 0) _exit(osr_pkg_install(dmi) ? 0 : 1);
        if (pid > 0) {
            int st;
            (void)waitpid(pid, &st, 0);
        }
    }
    osr_detect_export("ram");
#endif
}

/* run_sh_module -- the coexistence path: hand a `.sh` module to a shell.
 *
 * Nothing is sourced around it (see above): the facts reach it through the
 * environment, and the verbs no longer exist as shell functions. */
static int run_sh_module(const char *path) {
#ifdef _WIN32
    /* There is no shell to hand it to, and inventing one would mean shipping a
     * PowerShell dependency this core exists to remove. A module here is a
     * registry row or it is nothing. */
    osr_warnf("module not found: %s -- a module is a C unit registered in "
              "lib/modules.c, and there is no shell tier on this system",
              path);
    return 0;
#else
    char *argv[4];
    argv[0] = (char *)"sh";
    argv[1] = (char *)path;
    argv[2] = NULL;
    argv[3] = NULL;
    return osr_run(argv) == 0;
#endif
}

/* run_one -- one manifest entry, whichever tier owns it. The core wins where
 * both exist, and a rice.list never says which kind it asked for.
 *
 * A failing module ends the run, which is what a failing run_step inside a .sh
 * module did: a half-applied mutation is not something to limp on from. It ends
 * it SILENTLY -- the module has already said why, and install.sh added nothing
 * of its own here either (`set -e` simply stopped). */
static void run_one(const char *mod, long *n) {
    Str msg, path;

    *n += 1;
    {
        char num[32];
        sprintf(num, "%ld", *n);
        osr_setenv("OSR_STEP_N", num);
    }
    str_init(&msg);
    str_addzz(&msg, "module: ", mod, (const char *)NULL);
    osr_log_step(str_text(&msg));
    str_free(&msg);

    str_init(&path);
    if (osr_module_has(mod)) {
        if (!osr_module_run(mod, 0)) exit(1);
        str_free(&path);
        return;
    }
    str_addzz(&path, osr_root(), "/modules/", mod, ".sh", (const char *)NULL);
    if (!file_exists(str_text(&path)))
        osr_die("module not found: %s (%s)", mod, str_text(&path));
    if (!run_sh_module(str_text(&path))) exit(1);
    str_free(&path);
}

/* each_word -- `for x in $list` over an IFS-split string. */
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

static void check_module_name(const char *m, void *ctx) {
    Str path;
    (void)ctx;
    if (osr_module_has(m)) return;
    str_init(&path);
    str_addzz(&path, osr_root(), "/modules/", m, ".sh", (const char *)NULL);
    if (!file_exists(str_text(&path)))
        osr_die("module not found: %s (try --list-modules)", m);
    str_free(&path);
}

static void any_themable(const char *m, void *ctx) {
    if (osr_module_themable(m)) *(int *)ctx = 1;
}

static void run_word(const char *m, void *ctx) { run_one(m, (long *)ctx); }

static void one_rice(const char *p, void *ctx) {
    Str *rice = (Str *)ctx;
    if (rice->len > 0)
        osr_die("only one rice may be given (got '%s' and '%s')",
                str_text(rice), p);
    str_addz(rice, p);
}

#ifndef _WIN32
/* install_self_shim -- put `osr` itself on PATH.
 *
 * Everything that drives this harness from outside a terminal spells it as a
 * bare command: i3's `bindsym $mod+Shift+w exec osr wallpaper --next`, the
 * picker's actions (proteus.toml runs `osr theme {}`), a .desktop entry. None
 * of those go through a login shell and none of them can know where the
 * checkout is, so unless `osr` IS on PATH they die with
 *
 *     proteus: osr: No such file or directory (os error 2)
 *
 * which looks like a broken keybinding rather than a harness that never
 * installed its own front end. Nothing else did this: the launcher is a file
 * in the checkout, and a checkout is not on anybody's PATH.
 *
 * A SHIM, NOT A SYMLINK. The launcher resolves the tree from `dirname $0`, and
 * a symlink at ~/.local/bin/osr gives it a $0 whose directory has no lib/ in
 * it -- which is exactly the signal it reads as "detached", so it would clone
 * a SECOND copy of the repo and drive that instead of the checkout you
 * installed from. Exec'ing through a shim keeps $0 inside the tree.
 *
 * /usr/local/bin, NOT ~/.local/bin. ~/.local/bin is on PATH only because the
 * zsh and xprofile layers put it there, which makes the front end of the
 * harness depend on two modules of the harness having been installed first:
 * on a box whose shell os-rice does not own, `osr` is still not found, and the
 * binding still looks broken. /usr/local/bin is on every PATH there is -- login
 * shell or not, /bin/sh or not, this user or another -- which is what "on PATH"
 * has to mean for a command a keybinding names. Same place i3.c puts osr-term,
 * for the same reason. Termux has no /usr/local and no root, so there it is
 * $PREFIX/bin, which is that system's equivalent.
 *
 * Rewritten every run rather than seeded (§5): it is generated, it holds one
 * path, and that path moves when the checkout moves.
 *
 * Windows has no equivalent here - osr.ps1/osr.bat are the front end there and
 * a source-built binary's directory is put on PATH by lib/build.c.
 */
static void install_self_shim(void) {
    Str launcher, dst, text;
    int termux = osr_on_termux();

    str_initv(&launcher, &dst, &text, (Str *)NULL);
    str_addzz(&launcher, osr_root(), "/osr", (const char *)NULL);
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

static int cmd_run(int argc, char **argv) {
    Args a;
    Str modules, requires_, rice;
    long total, n = 0;
    char num[32];

    parse_args(&a, argc, argv);
    if (a.verbose) osr_setenv("OSR_VERBOSE", "1");

    if (strcmp(a.action, "usage") == 0) {
        cmd_usage();
        return 0;
    }
    if (strcmp(a.action, "list") == 0) {
        printf("Available rices:\n");
        list_dir("rices", "rice.list", NULL);
        return 0;
    }
    if (strcmp(a.action, "list-themes") == 0) {
        printf("Available themes:\n");
        list_themes();
        return 0;
    }
    if (strcmp(a.action, "list-modules") == 0) {
        printf("Available modules:\n");
        cmd_list_modules();
        return 0;
    }
    if (strcmp(a.action, "error") == 0)
        osr_die("unknown option: %s", a.action_arg);
    if (strcmp(a.action, "missing-arg") == 0) osr_die("%s", a.action_arg);

    /* --- detection + identity ------------------------------------------- */
    osr_detect_export("all");
    osr_resolve_user(a.user);

    /* --- theme-only: the hotkey path (§6a) -------------------------------
     * Everything below this block - the hardware report, the sudo warm-up, the
     * DMI probe that may INSTALL dmidecode - exists to make package decisions.
     * A theme apply makes none, and it runs from a key press with no terminal
     * attached, so it must not touch a package manager, prompt for a password,
     * or take a second. It returns here rather than threading an `if` through
     * the rest of the function. */
    if (a.theme_only[0] != '\0') {
        (void)osr_apply_theme(a.theme);
        if (a.no_reload[0] == '\0') osr_reload_all();
        {
            Str msg;
            str_init(&msg);
            str_addzz(&msg, "theme '", env_str("OSR_THEME", ""), "' applied",
                      (const char *)NULL);
            osr_success_line(str_text(&msg));
            str_free(&msg);
        }
        str_free(&a.pos);
        return 0;
    }

    /* The detected facts, one line each, only the facets that were detected
     * (§7). VERSION_ID is absent on rolling releases and drops out of the line
     * there. */
    (void)cmd_report("base");
    /* POSIX: warm the sudo ticket now, because the DMI probe below needs root
     * and asking twice is what section 7 exists to prevent. Windows cannot
     * answer yet -- see the second call, after the manifest resolves. */
    privilege_warmup(NULL);
    ram_retry();
    (void)cmd_report("hw");

    /* --- resolve what to run: a rice manifest, or explicit --module names --
     */
    str_initv(&modules, &requires_, &rice, (Str *)NULL);
    if (a.module_mode[0] != '\0') {
        int themable = 0;
        Str want;

        str_addz(&modules, str_text(&a.pos));
        if (count_words(str_text(&modules)) == 0) {
            usage_to(stderr);
            osr_die("no module specified");
        }
        each_word(str_text(&modules), check_module_name, NULL);

        /* A standalone module still gets theme-owned 90-* layers, but only
         * where a theme has anywhere to land: `osr module benchmark` installs
         * stress-ng and reads no theme file at any point, so putting the picker
         * in front of it asked a question whose answer was then discarded. */
        each_word(str_text(&modules), any_themable, &themable);

        /* An explicit --theme is honoured whatever the module set: naming a
         * theme is not a question. Neither is a theme this box has already been
         * painted with -- that is the answer the picker would be asking for, so
         * a machine with a theme applied installs a module in that theme
         * instead of stopping to ask again. A recorded theme that no longer
         * exists in themes/ falls back to asking rather than aborting the run,
         * which is why this is a directory test and not osr_theme_exists (that
         * one is fatal on a miss, by design, for a name the user typed). */
        str_init(&want);
        str_addz(&want, a.theme);
        if (want.len == 0) {
            Str dir;
            osr_state_get(&want, "theme");
            str_init(&dir);
            str_addzz(&dir, osr_root(), "/themes/", str_text(&want),
                      (const char *)NULL);
            if (want.len == 0 || !dir_exists(str_text(&dir))) str_reset(&want);
            str_free(&dir);
        }
        if (a.theme[0] != '\0' || themable)
            osr_resolve_theme(str_text(&want));
        else
            osr_unset_theme();
        str_free(&want);
    } else {
        Str list, want;

        each_word(str_text(&a.pos), one_rice, &rice);
        if (rice.len == 0) {
            usage_to(stderr);
            osr_die("no rice specified");
        }
        str_init(&list);
        str_addzz(&list, osr_root(), "/rices/", str_text(&rice),
                  (const char *)NULL);
        osr_setenv("OSR_RICE_DIR", str_text(&list));
        str_addz(&list, "/rice.list");
        if (!file_exists(str_text(&list)))
            osr_die("rice not found: %s (try --list)", str_text(&rice));
        osr_setenv("OSR_RICE", str_text(&rice));
        if (!read_manifest(&modules, &requires_, str_text(&list)))
            osr_die("rice not found: %s (try --list)", str_text(&rice));
        str_free(&list);

        /* The theme that owns this run's 90-* layers: --theme wins, else the
         * manifest's `theme:`, else the default. Overriding it is supported on
         * purpose - a rice is a package set, and any theme paints any of them.
         */
        str_init(&want);
        str_addz(&want, a.theme);
        if (want.len == 0) osr_rice_default_theme(&want, str_text(&rice));
        if (want.len == 0) str_addz(&want, env_str("OSR_DEFAULT_THEME", "xin"));
        osr_resolve_theme(str_text(&want));
        str_free(&want);

        /* Preconditions (§10 Tier 1): fail clean before any mutation if the
         * host cannot run this rice. Runs on switch too - you cannot switch
         * into a rice the hardware cannot support. */
        if (requires_.len > 0) {
            /* Split in place into a NULL-terminated vector, sized from the
             * manifest itself so a rice with any number of predicates is
             * checked in full -- a truncated list would pass a host that the
             * dropped predicate rules out. */
            const char **want_list;
            size_t count = 0;
            Str copy;
            char *p;

            str_init(&copy);
            str_addz(&copy, str_text(&requires_));
            want_list = (const char **)malloc(
                (count_words(str_text(&requires_)) + 1) * sizeof *want_list);
            if (want_list == NULL) osr_die_oom();
            p = copy.p;
            while (*p != '\0') {
                while (*p != '\0' && is_space(*p)) *p++ = '\0';
                if (*p == '\0') break;
                want_list[count++] = p;
                while (*p != '\0' && !is_space(*p)) p++;
            }
            want_list[count] = NULL;
            if (count > 0) osr_preflight(want_list);
            free((void *)want_list);
            str_free(&copy);
        }
    }

    /* Windows: now that the module list is known, ask the map whether any of
     * it needs Administrator, and if so take the one UAC prompt before any
     * work starts. On POSIX the ticket above already covers it. */
    privilege_warmup(str_text(&modules));

    /* `osr` on PATH, before the modules run: a module (or a config layer one
     * of them writes) that names the command gets one that resolves. */
#ifndef _WIN32
    install_self_shim();
#endif

    total = count_words(str_text(&modules));
    sprintf(num, "%ld", total);
    osr_setenv("OSR_STEP_TOTAL", num);
    osr_setenv("OSR_STEP_N", "0");

    each_word(str_text(&modules), run_word, &n);

    /* --- theme-owned whole-dir configs + wallpaper (rice mode only) --------
     * The `config:` dirs come from the THEME's manifest, not the rice's: they
     * are appearance (GTK colors, xsettingsd, fontconfig) and must travel with
     * the theme onto whichever rice it is applied to. */
    if (a.module_mode[0] == '\0') {
        (void)osr_apply_theme_configs();
        (void)osr_apply_wallpaper();
        /* Record what is now applied. `rice` is what makes a later `osr theme`
         * cheap AND correct: it narrows the layer set to this manifest's
         * modules, so a theme switch never writes configs for programs this
         * rice never installed. */
        (void)osr_state_set("rice", str_text(&rice));
        (void)osr_state_set("theme", env_str("OSR_THEME", ""));
        {
            char stamp[32];
            sprintf(stamp, "%ld", (long)time(NULL));
            (void)osr_state_set("applied", stamp);
        }
    }

    final_line(a.module_mode, str_text(&modules),
               env_str("OSR_MODE", "install"), str_text(&rice));

    str_freev(&modules, &requires_, &rice, &a.pos, (Str *)NULL);
    return 0;
}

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
        list_dir("rices", "rice.list", NULL);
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
        return cmd_final(argv[2], argv[3], argv[4], argv[5]);
    }
    if (strcmp(argv[1], "run") == 0) return cmd_run(argc - 2, argv + 2);
    return usage_err();
}
