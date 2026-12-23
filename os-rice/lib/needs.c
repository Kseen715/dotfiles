/* lib/needs.c -- the needs table and the facts it is checked against. See
 * lib/needs.h.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <sys/utsname.h>
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "module.h"

#include "build.h"
#include "buildkit.h"
#include "cmds.h"
#include "elevate.h"
#include "needs.h"

/* Need -- a row of the table. One with a module begins that module's needs,
 * and the rows up to the next such row are its. */
typedef struct {
    const char *module;
    const char *fact;
    const char *op;
    const char *value;
    NeedLevel unmet;
    int systems; /* of a module's row: the systems it is for */
} Need;

#undef OSR_MODULE
#undef OSR_NEED
#define OSR_MODULE(name, fn, systems, theme) \
    { name, NULL, NULL, NULL, NEED_OK, systems },
#define OSR_NEED(fact, op, value, unmet) { NULL, fact, op, value, unmet, 0 },

static const Need needs[] = {
#include "../build/modules.gen.h"
};
#define NEED_COUNT (sizeof(needs) / sizeof(needs[0]))

/* HERE -- this system, as an OSR_MODULE row names it. */
#ifdef _WIN32
#define HERE OSR_WINDOWS
#else
#define HERE OSR_POSIX
#endif

/* foreign_facts -- the facts only the other system has. A module both have
 * states its needs of each in one list, and those of the other do not apply. */
static const char *const foreign_facts[] = {
#ifdef _WIN32
    "kernel", "glibc", "libc", "kmod", "init", "disk", "desktop", "session",
#else
    "windows", "admin",
#endif
    NULL
};

/* --- the facts ----------------------------------------------------------- */

/* kernel_version -- `uname -r`, "" on Windows. */
static const char *kernel_version(void) {
#ifdef _WIN32
    return "";
#else
    static struct utsname un;
    if (un.release[0] == '\0' && uname(&un) != 0) return "";
    return env_str("OSR_KERNEL", un.release);
#endif
}

/* windows_build -- the Windows build number ("19045"), "" elsewhere. */
static const char *windows_build(void) {
#ifdef _WIN32
    if (env_str("OSR_VERSION", "")[0] == '\0') osr_detect_export("all");
    return env_str("OSR_VERSION", "");
#else
    return "";
#endif
}

/* glibc_version -- "2.41", or "" where there is none to ask. Asked of the
 * system, not of the C library this program was built with. */
static const char *glibc_version(void) {
    static char version[32];
    static int asked = 0;
    char *argv[] = { (char *)"getconf", (char *)"GNU_LIBC_VERSION", NULL };
    Str out;

    if (!asked && osr_have_cmd(argv[0])) {
        str_init(&out);
        if (osr_run_capture(argv, &out))
            (void)sscanf(str_text(&out), "glibc %31s", version);
        str_free(&out);
    }
    asked = 1;
    return env_str("OSR_GLIBC", version);
}

/* libc_name -- "glibc" or "musl", by the program loader each installs, or
 * "other". glibc first: a glibc system may have musl beside it. */
static const char *libc_name(void) {
#ifndef _WIN32
    Str musl;
    int found;

    if (glibc_version()[0] != '\0' || bld_has_glibc()) return "glibc";
    str_init(&musl);
    str_addzz(&musl, "/lib/ld-musl-", bld_arch(), ".so.1", (const char *)NULL);
    found = file_exists(str_text(&musl));
    str_free(&musl);
    if (found) return "musl";
#endif
    return "other";
}

/* cpu_name -- "intel" or "amd", else the vendor as the CPU reports it. */
static const char *cpu_name(void) {
    const char *vendor = env_str("OSR_CPU_VENDOR", "");

    if (strcmp(vendor, "GenuineIntel") == 0) return "intel";
    if (strcmp(vendor, "AuthenticAMD") == 0) return "amd";
    return vendor;
}

/* disk_free -- GiB free where /opt is, or will be. */
static const char *disk_free(void) {
#ifdef _WIN32
    return "";
#else
    static char gib[32];
    sprintf(gib, "%ldGiB free",
            osr_free_mib(dir_exists("/opt") ? "/opt" : "/") / 1024);
    return gib;
#endif
}

/* fact_text -- the machine's value of a fact, "" when it has none; NULL for a
 * fact that is a yes/no probe or not known at all. */
static const char *fact_text(const char *fact) {
    if (strcmp(fact, "arch") == 0) return env_str("OSR_ARCH", "");
    if (strcmp(fact, "init") == 0) return osr_mod_init();
    if (strcmp(fact, "distro") == 0) return osr_mod_distro();
    if (strcmp(fact, "pkg") == 0) return osr_mod_pkg();
    if (strcmp(fact, "virt") == 0) return env_str("OSR_VIRT", "none");
    if (strcmp(fact, "release") == 0) return env_str("OSR_VERSION_ID", "");
    if (strcmp(fact, "ram") == 0) return env_str("OSR_RAM_TOTAL", "");
    if (strcmp(fact, "desktop") == 0) return env_str("XDG_CURRENT_DESKTOP", "");
    if (strcmp(fact, "session") == 0) return env_str("XDG_SESSION_TYPE", "");
    if (strcmp(fact, "admin") == 0) return osr_is_admin() ? "yes" : "no";
    if (strcmp(fact, "kernel") == 0) return kernel_version();
    if (strcmp(fact, "windows") == 0) return windows_build();
    if (strcmp(fact, "glibc") == 0) return glibc_version();
    if (strcmp(fact, "libc") == 0) return libc_name();
    if (strcmp(fact, "cpu") == 0) return cpu_name();
    if (strcmp(fact, "disk") == 0) return disk_free();
    return NULL;
}

/* is_number -- is the fact ordered, so that < and > mean something? */
static int is_number(const char *fact) {
    return strcmp(fact, "kernel") == 0 || strcmp(fact, "windows") == 0
           || strcmp(fact, "glibc") == 0 || strcmp(fact, "release") == 0
           || strcmp(fact, "ram") == 0 || strcmp(fact, "disk") == 0;
}

/* gpu_present -- 1 when detection counted a GPU (the answer on a system with
 * no /dev/dri) or a renderD* node sits under OSR_DRI, default /dev/dri: the
 * render nodes, not card* (a headless framebuffer has one too). */
static int gpu_present(void) {
    Str names;
    size_t pos = 0;
    Line line;
    int found = 0;

    if (env_long("OSR_GPU_COUNT", 0) > 0) return 1;

    str_init(&names);
    osr_list_dir(&names, env_str("OSR_DRI", "/dev/dri"), NULL, NULL);
    while (!found && next_line(str_text(&names), names.len, &pos, &line))
        if (line.len > 7 && memcmp(line.start, "renderD", 7) == 0) found = 1;
    str_free(&names);
    return found;
}

/* kmod_present -- is the driver in the running kernel, or loadable into it?
 * Loadable counts: what needs it loads it. With no modprobe to ask, yes: not
 * knowing is no reason to refuse. */
static int kmod_present(const char *name) {
    char *argv[] = { (char *)"modprobe", (char *)"-n", (char *)"-q", NULL,
                     NULL };
    Str dir;
    int found;

    str_init(&dir);
    str_addzz(&dir, env_str("OSR_SYSMOD", "/sys/module"), "/", name,
              (const char *)NULL);
    found = dir_exists(str_text(&dir));
    str_free(&dir);

    argv[3] = (char *)name;
    return found || !osr_have_cmd(argv[0]) || osr_run_quiet(argv) == 0;
}

/* desktop_is -- does either session variable name this desktop? They hold a
 * list in any case ("ubuntu:GNOME"), so the name is looked for inside. */
static int desktop_is(const char *name) {
    static const char *const vars[] = { "XDG_CURRENT_DESKTOP",
                                        "XDG_SESSION_DESKTOP" };
    size_t v, n = strlen(name);

    for (v = 0; v < sizeof(vars) / sizeof(vars[0]); v++) {
        const char *p;
        for (p = env_str(vars[v], ""); *p != '\0'; p++) {
            size_t i = 0;
            while (i < n && tolower((unsigned char)p[i]) == name[i]) i++;
            if (n > 0 && i == n) return 1;
        }
    }
    return 0;
}

static int can_run(const char *module);

/* --- comparing ----------------------------------------------------------- */

/* fact_is -- does the fact equal this one value? -1 for a fact this build
 * does not know. */
static int fact_is(const char *fact, const char *value) {
    const char *have;

    if (strcmp(fact, "cmd") == 0) return osr_have_cmd(value);
    if (strcmp(fact, "kmod") == 0) return kmod_present(value);
    if (strcmp(fact, "module") == 0) return can_run(value);
    if (strcmp(fact, "desktop") == 0) return desktop_is(value);
    if (strcmp(fact, "gpu") == 0 && strcmp(value, "present") == 0)
        return gpu_present();

    have = fact_text(fact);
    if (have == NULL) return -1;
    if (strcmp(have, value) == 0) return 1;
    /* A console or an SSH login says nothing of the session to come. */
    if (strcmp(fact, "session") == 0)
        return strcmp(have, "x11") != 0 && strcmp(have, "wayland") != 0;
    /* dpkg's name for it, and Windows' own for aarch64. */
    if (strcmp(fact, "arch") == 0)
        return strcmp(env_str("OSR_ARCH_DEB", ""), value) == 0
               || (strcmp(have, "arm64") == 0 && strcmp(value, "aarch64") == 0);
    if (strcmp(fact, "release") == 0)
        return strcmp(env_str("OSR_CODENAME", ""), value) == 0;
    return is_number(fact) && *have != '\0' && osr_ver_cmp(have, value) == 0;
}

/* fact_is_any -- fact_is over `|`-separated values: 1 when any holds, else -1
 * when one could not be asked, else 0. An empty alternative is skipped, not a
 * wildcard. */
static int fact_is_any(const char *fact, const char *values) {
    const char *p = values;
    int listed = strchr(values, '|') != NULL;
    int any = 0;
    Str one;

    str_init(&one);
    do {
        size_t n = strcspn(p, "|");
        if (n > 0 || !listed) {
            int is;
            str_reset(&one);
            str_add(&one, p, n);
            is = fact_is(fact, str_text(&one));
            if (is != 0) any = is;
        }
        p += n;
    } while (any != 1 && *p++ == '|');
    str_free(&one);
    return any;
}

/* fact_ordered -- <, <=, > or >= on a numeric fact. */
static int fact_ordered(const char *fact, const char *op, const char *value) {
    const char *have = fact_text(fact);
    int c;

    /* A glibc with no getconf to ask its version: present is all we know. */
    if (*have == '\0' && strcmp(fact, "glibc") == 0)
        return strcmp(libc_name(), "glibc") == 0;
    if (*have == '\0') return 0;
    c = osr_ver_cmp(have, value);
    return (c < 0 && op[0] == '<') || (c > 0 && op[0] == '>')
           || (c == 0 && op[1] == '=');
}

int osr_need_met(const char *fact, const char *op, const char *value) {
    int is = -1;

    if (strcmp(op, "==") == 0) {
        is = fact_is_any(fact, value);
    } else if (strcmp(op, "!=") == 0) {
        is = fact_is_any(fact, value);
        if (is >= 0) is = !is;
    } else if (is_number(fact)
               && (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0
                   || strcmp(op, ">") == 0 || strcmp(op, ">=") == 0)) {
        is = fact_ordered(fact, op, value);
    }
    if (is < 0)
        osr_warnf("unknown require predicate '%s %s %s' - ignoring", fact, op,
                  value);
    return is != 0;
}

/* --- the table ----------------------------------------------------------- */

/* detect -- have the facts detected when nothing has yet. */
static void detect(void) {
    (void)osr_mod_pkg();
#ifdef _WIN32
    /* Its package manager is a constant there, so asking detects nothing. */
    if (env_str("OSR_ARCH", "")[0] == '\0') osr_detect_export("all");
#endif
}

/* applies -- is the need about something this system has at all? */
static int applies(const Need *n) {
    size_t i;

    for (i = 0; foreign_facts[i] != NULL; i++)
        if (strcmp(foreign_facts[i], n->fact) == 0) return 0;
    return 1;
}

/* next_need -- the index, from i on, of the next need of module (NULL: of any
 * this system has) that applies here; NEED_COUNT after the last. *of is the
 * name of the module it is of, "" while passing one of the other system. */
static size_t next_need(size_t i, const char *module, const char **of) {
    for (; i < NEED_COUNT; i++) {
        if (needs[i].module != NULL)
            *of = needs[i].systems & HERE ? needs[i].module : "";
        else if (**of != '\0' && (module == NULL || strcmp(*of, module) == 0)
                 && applies(&needs[i]))
            break;
    }
    return i;
}

/* can_run -- could module run here, and every module it needs? One not meant
 * for this system is skipped, which is no obstacle. nob.c refuses to build a
 * loop, so this ends. */
static int can_run(const char *module) {
    const char *of = "";
    size_t i;

    if (!osr_module_has(module)) return 0;
    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of)) {
        const Need *n = &needs[i];
        int counts = n->unmet == NEED_SKIP || n->unmet == NEED_FAIL;
        if (counts && !osr_need_met(n->fact, n->op, n->value))
            return n->unmet == NEED_SKIP;
    }
    return 1;
}

void osr_needs_modules(Str *out, const char *module, NeedLevel level) {
    const char *of = "";
    size_t i;

    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of))
        if (strcmp(needs[i].fact, "module") == 0
            && (level == NEED_OK || needs[i].unmet == level))
            (void)add_line(out, needs[i].value);
}

/* say_unmet -- one unmet need of module, and what follows from it. */
static void say_unmet(const char *module, const Need *n) {
    const char *have = fact_text(n->fact);
    const char *then = n->unmet == NEED_HINT ? "it may not work in this session"
                       : n->unmet == NEED_WARN ? "it may not work"
                                               : "skipping";
    void (*say)(const char *, ...) =
        n->unmet == NEED_SKIP ? osr_infof : osr_warnf;

    if (strcmp(n->fact, "module") == 0)
        say("%s needs the module %s, which cannot run here - %s", module,
            n->value, then);
    else if (have == NULL)
        say("%s needs %s %s %s, not found here - %s", module, n->fact, n->op,
            n->value, then);
    else
        say("%s needs %s %s %s, and this system has %s - %s", module, n->fact,
            n->op, n->value, *have != '\0' ? have : "none", then);
}

NeedLevel osr_needs_check(const char *module) {
    const char *of = "";
    size_t i;

    detect();
    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of)) {
        const Need *n = &needs[i];

        if (n->unmet == NEED_HINT) continue;
        if (strcmp(n->fact, "admin") == 0)
            (void)osr_elevate_now("this module changes the whole machine.");
        if (osr_need_met(n->fact, n->op, n->value)) continue;
        say_unmet(module, n);
        if (n->unmet != NEED_WARN) return n->unmet;
    }
    return NEED_OK;
}

int osr_needs_distro(const char *module, int glibc) {
    const char *of = "";
    size_t i;

    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of)) {
        const Need *n = &needs[i];
        if ((strcmp(n->fact, "pkg") == 0 || strcmp(n->fact, "distro") == 0)
            && !osr_need_met(n->fact, n->op, n->value))
            return 0;
        if (strstr(n->fact, "libc") != NULL && !glibc) return 0;
    }
    return 1;
}

void osr_needs_hints(const char *module) {
    const char *of = "";
    size_t i;

    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of)) {
        const Need *n = &needs[i];
        if (n->unmet == NEED_HINT && !osr_need_met(n->fact, n->op, n->value))
            say_unmet(module, n);
    }
}

/* cell -- append text and the spaces that fill its column. */
static void cell(Str *out, const char *text, size_t width) {
    size_t n = strlen(text);

    str_addz(out, text);
    while (n++ < width) str_addc(out, ' ');
}

void osr_mark(Str *out, const char *text, const char *color_name) {
    expand_b(out, color(color_name));
    cell(out, text, sizeof("NOK") + 1);
    expand_b(out, color("OSR_NC"));
}

/* mark_value -- append a need's value; in a list, the alternatives this
 * machine matches are underlined where color is on. */
static void mark_value(Str *out, const Need *n) {
    int plain = strchr(n->value, '|') == NULL || color("OSR_NC")[0] == '\0';
    const char *p = n->value;
    Str one;

    str_init(&one);
    while (!plain && *p != '\0') {
        size_t len = strcspn(p, "|");
        int is;

        str_reset(&one);
        str_add(&one, p, len);
        is = fact_is(n->fact, str_text(&one)) == 1;
        if (is) str_addz(out, "\033[4m");
        str_add(out, p, len);
        if (is) (void)expand_b(out, color("OSR_NC"));
        p += len;
        if (*p == '|') str_addc(out, *p++);
    }
    if (plain) str_addz(out, n->value);
    str_free(&one);
}

/* widest -- the width of a column that holds texts up to n long. */
static size_t widest(size_t n, const char *text) {
    return strlen(text) > n ? strlen(text) : n;
}

/* Columns -- how wide a list's module and fact columns are. */
typedef struct {
    size_t name;
    size_t fact;
} Columns;

/* list_need -- one line of the list: a need of module, and why it has it
 * where its row does not say. With out NULL only w is made to fit it. */
static void list_need(Str *out, Columns *w, const char *module, const Need *n,
                      const char *why) {
    const char *have;
    int met, blocks;

    if (out == NULL) {
        w->name = widest(w->name, module);
        w->fact = widest(w->fact, n->fact);
        return;
    }
    have = fact_text(n->fact);
    met = osr_need_met(n->fact, n->op, n->value);
    blocks = n->unmet == NEED_FAIL || n->unmet == NEED_SKIP;

    cell(out, module, w->name + 2);
    osr_mark(out, met ? "OK" : "NOK",
             met      ? "OSR_GREEN"
             : blocks ? "OSR_RED"
                      : "OSR_YELLOW");
    cell(out, n->fact, w->fact + 1);
    cell(out, n->op, 3);
    /* The value last: one long list would push a column after it away. */
    mark_value(out, n);
    if (is_number(n->fact))
        str_addzz(out, " (", *have != '\0' ? have : "none", " here)",
                  (const char *)NULL);
    str_addzz(out, why, "\n", (const char *)NULL);
}

/* list_needs -- list_need for every row of module, NULL: of all. */
static void list_needs(Str *out, Columns *w, const char *module) {
    const char *of = "";
    size_t i;

    for (i = next_need(0, module, &of); i < NEED_COUNT;
         i = next_need(i + 1, module, &of))
        list_need(out, w, of, &needs[i], "");
}

/* list_providers -- list_need for the modules that provide what module's
 * packages install through here, such as rust for a cargo: one. */
static void list_providers(Str *out, Columns *w, const char *module,
                           Str *modules) {
    Str names, deps, name, spec, why, shown;
    const char *p;

    str_initv(&names, &deps, &name, &spec, &why, &shown, (Str *)NULL);
    (void)osr_module_packages(&names, &deps, module);
    for (p = str_text(&names); next_word(&p, &name);) {
        Need n = { NULL, "module", "==", NULL, NEED_FAIL, 0 };

        str_reset(&spec);
        osr_pkgmap_resolve(&spec, str_text(&name));
        n.value = osr_pkg_module(str_text(&spec));
        if (n.value == NULL || !add_line(&shown, n.value)) continue;
        (void)add_line(modules, n.value);
        str_setz(&why, " (for ", str_text(&name), ")", (const char *)NULL);
        list_need(out, w, module, &n, str_text(&why));
    }
    str_freev(&names, &deps, &name, &spec, &why, &shown, (Str *)NULL);
}

/* list_module -- the needs of module, then those of each module it needs. The
 * list of modules grows while it is read, each on it once, so a loop cannot
 * keep it growing. */
static void list_module(Str *out, Columns *w, const char *module) {
    Str modules, name;
    size_t pos = 0;
    Line line;

    str_initv(&modules, &name, (Str *)NULL);
    (void)add_line(&modules, module);
    while (next_line(str_text(&modules), modules.len, &pos, &line)) {
        str_reset(&name);
        str_add(&name, line.start, line.len);
        osr_needs_modules(&modules, str_text(&name), NEED_OK);
        list_needs(out, w, str_text(&name));
        list_providers(out, w, str_text(&name), &modules);
    }
    str_freev(&modules, &name, (Str *)NULL);
}

void osr_needs_list(Str *out, const char *module) {
    Columns w = { 0, 0 };

    detect();
    if (module == NULL) {
        list_needs(NULL, &w, NULL);
        list_needs(out, &w, NULL);
    } else {
        list_module(NULL, &w, module);
        list_module(out, &w, module);
    }
}
