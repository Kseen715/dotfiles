/* lib/modules.c -- the registry: every module, on either system.
 *
 * A rice manifest names modules and the runner runs each one. A module is one
 * file, modules/<name>.c, that describes itself with OSR_MODULE and
 * OSR_NEED (lib/module.h); nob.c collects those rows into
 * build/modules.gen.h, and the table below is made from them.
 *
 * A module only one system can run is not offered on the other: `osr module
 * has flameshot` answering yes on Windows and then installing nothing is
 * worse than answering no, because the runner's next move depends on it.
 *
 *   osr module list           every module, one per line
 *   osr module has <name>     exit 0 when this build owns that name
 *   osr module needs [name]   what it needs of the machine (lib/needs.c)
 *   osr module check <name>   its packages on every distro (lib/modcheck.c)
 *   osr module themable <name>  exit 0 when it consumes the theme
 *   osr module run <name>     install it
 *   osr module run --theme-only <name>   only its theme layer (§6a)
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
#include "module.h"
#include "needs.h"

#ifndef _WIN32
#include <unistd.h>
#endif

/* One registry row. */
typedef struct {
    const char *name;
    int systems;  /* OSR_POSIX, OSR_WINDOWS or both */
    int themable; /* does it read the resolved theme at all? */
    int (*run)(void);
} ModuleRow;

enum { NOT_THEMABLE, THEMABLE };

/* Runtime builds keep this table as the authoritative POSIX module catalog but
 * do not create references to module objects. Static builds retain the direct
 * function pointers and therefore still need no compiler at execution time. */
#ifdef OSR_RUNTIME_MODULES
#define MODULE_RUN(fn) NULL
#else
#define MODULE_RUN(fn) fn
#endif

/* ROW is what a module of this system becomes; one of the other, nothing. */
#ifdef _WIN32
#define ROW_OSR_POSIX(name, fn, systems, theme)
#define ROW_OSR_WINDOWS(name, fn, systems, theme) ROW(name, fn, systems, theme)
#else
#define ROW_OSR_POSIX(name, fn, systems, theme) ROW(name, fn, systems, theme)
#define ROW_OSR_WINDOWS(name, fn, systems, theme)
#endif
#define ROW_OSR_BOTH(name, fn, systems, theme) ROW(name, fn, systems, theme)

#undef OSR_MODULE
#define OSR_MODULE(name, fn, systems, theme) \
    ROW_##systems(name, fn, systems, theme)

#define ROW(name, fn, systems, theme) int osrm_##fn(void);
#include "../build/modules.gen.h"
#undef ROW

static const ModuleRow modules[] = {
#define ROW(name, fn, systems, theme) \
    { name, systems, theme, MODULE_RUN(osrm_##fn) },
#include "../build/modules.gen.h"
#undef ROW
};
#define MODULE_COUNT (sizeof(modules) / sizeof(modules[0]))

/* find -- the registry row named name, or NULL. */
static const ModuleRow *find(const char *name) {
    size_t i;
    for (i = 0; i < MODULE_COUNT; i++) {
        if (strcmp(modules[i].name, name) == 0) return &modules[i];
    }
    return NULL;
}

int osr_module_has(const char *name) { return find(name) != NULL; }

int osr_module_systems(const char *name) {
    const ModuleRow *m = find(name);
    return m != NULL ? m->systems : 0;
}

/* started -- the modules this process has begun. Each runs once however many
 * need it, and a loop ends at the one that closes it. */
static Str started;

/* run_optional -- a module the caller can go on without, in a process of its
 * own where there is fork: a failed step ends the process it runs in. Returns
 * 1 when it succeeded, or ran before. */
static int run_optional(const char *name) {
#ifndef _WIN32
    pid_t pid;

    if (has_line(&started, name)) return 1;
    pid = osr_fork();
    if (pid == 0) {
        int ok = osr_module_run(name, 0) > 0;
        fflush(stdout);
        _exit(ok ? 0 : 1);
    }
    (void)add_line(&started, name);
    return pid > 0 && osr_wait(pid) == 0;
#else
    return osr_module_run(name, 0) > 0;
#endif
}

/* run_needed -- run the modules name needs at this level, each of which first
 * runs its own; 0 when one failed. */
static int run_needed(const char *name, NeedLevel level, int theme_only) {
    Str list, one;
    const char *p;
    int ok = 1;

    str_initv(&list, &one, (Str *)NULL);
    osr_needs_modules(&list, name, level);
    for (p = str_text(&list); next_word(&p, &one);)
        if (level == NEED_WARN && !theme_only
                ? !run_optional(str_text(&one))
                : osr_module_run(str_text(&one), theme_only) <= 0) {
            osr_warnf("%s needs the module %s, which failed", name,
                      str_text(&one));
            ok = 0;
        }
    str_freev(&list, &one, (Str *)NULL);
    return ok;
}

int osr_module_run(const char *name, int theme_only) {
    const ModuleRow *m;
    int ok, needed;

    if (theme_only) osr_set_theme_only(1);
    m = find(name);
    if (m == NULL) {
        osr_warn("no such C module");
        return 0;
    }
    /* A module with no theme layer has nothing to do on a theme pass, and
     * running it would install: theme-only neutralises the package and
     * service verbs but not a plain command, so `rust` would still shell out
     * to cargo and `cliphist` to go. */
    if (theme_only && !m->themable) return 1;

    if (!theme_only) {
        NeedLevel unmet = osr_needs_check(name);
        if (unmet != NEED_OK) return unmet == NEED_SKIP ? 1 : -1;
    }
    if (!add_line(&started, name)) return 1;
    if (!run_needed(name, NEED_FAIL, theme_only)) return 0;
    needed = run_needed(name, NEED_WARN, theme_only);

#ifdef OSR_RUNTIME_MODULES
    ok = osr_module_runtime_run(name);
#else
    ok = m->run();
#endif
    ok = ok && needed;
    /* Recorded so a theme apply repaints what is installed, not only what
     * the rice manifest shipped. The record exists only for that repaint, so
     * not on a theme pass (which would turn the rice's own list into state on
     * the first switch) and not for a module that paints nothing. */
    if (ok && !theme_only && m->themable) (void)osr_installed_add(name);
    return ok;
}

int osr_module_themable(const char *name) {
    const ModuleRow *m = find(name);
    return m != NULL && m->themable;
}

void osr_module_names(Str *out) {
    size_t i;
    for (i = 0; i < MODULE_COUNT; i++) {
        str_addzz(out, modules[i].name, "\n", (const char *)NULL);
    }
}

/* usage -- print `osr module`'s usage to stderr and return 2. */
static int usage(void) {
    fputs("usage: osr module <subcommand> [name]\n\n", stderr);
    fputs("  list              every module this tier implements\n", stderr);
    fputs("  has <name>        exit 0 when it does implement <name>\n", stderr);
    fputs("  needs [name]      what it needs of the machine, and is it met\n",
          stderr);
    fputs("  check <name>      what its packages are called on every distro\n",
          stderr);
    fputs("  themable <name>   exit 0 when it consumes the resolved theme\n",
          stderr);
    fputs("  run <name>        install it\n", stderr);
    fputs("  run --theme-only <name>  only its theme layer, no installs\n",
          stderr);
    fputs("  pkgmap <name>     what lib/pkgmap resolves that name to\n",
          stderr);
    return 2;
}

/* print_needs -- `osr module needs`, of one module or (NULL) of all. */
static int print_needs(const char *name) {
    Str out;

    if (name != NULL && find(name) == NULL)
        osr_die("module not found: %s", name);
    str_init(&out);
    osr_needs_list(&out, name);
    if (out.len == 0)
        str_addzz(&out, name, "  no requirements\n", (const char *)NULL);
    out_flush(&out);
    str_free(&out);
    return 0;
}

int osr_module_main(int argc, char **argv) {
    /* Over 40 lines: one branch per subcommand. */
    if (argc < 2) return usage();

    if (strcmp(argv[1], "list") == 0 && argc == 2) {
        Str out;
        str_init(&out);
        osr_module_names(&out);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "pkgmap") == 0 && argc == 3) {
        /* The resolver alone, so a test can check it without installing. */
        Str out;
        str_init(&out);
        osr_pkgmap_resolve(&out, argv[2]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "has") == 0 && argc == 3) {
        return find(argv[2]) != NULL ? 0 : 1;
    }
    if (strcmp(argv[1], "needs") == 0 && argc <= 3)
        return print_needs(argc == 3 ? argv[2] : NULL);
    if (strcmp(argv[1], "check") == 0 && argc == 3) {
        if (find(argv[2]) == NULL) osr_die("module not found: %s", argv[2]);
        return osr_module_check(argv[2]);
    }
#ifdef OSR_RUNTIME_MODULES
    if (strcmp(argv[1], "load") == 0 && argc == 3)
        return find(argv[2]) != NULL && osr_module_runtime_load(argv[2]) ? 0
                                                                         : 1;
#endif
    if (strcmp(argv[1], "themable") == 0 && argc == 3) {
        return osr_module_themable(argv[2]) ? 0 : 1;
    }
    if (strcmp(argv[1], "run") == 0 && (argc == 3 || argc == 4)) {
        int theme_only = argc == 4;
        if (theme_only && strcmp(argv[2], "--theme-only") != 0) return usage();
        return osr_module_run(argv[theme_only ? 3 : 2], theme_only) > 0 ? 0 : 1;
    }
    return usage();
}
