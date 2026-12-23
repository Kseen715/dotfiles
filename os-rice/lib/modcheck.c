/* lib/modcheck.c -- `osr module check <name>`: what each package a module
 * installs is called on every distro, and which of those names do not exist.
 *
 * The packages are read out of modules/<name>.c, so there is no second list to
 * keep. Each is resolved through lib/pkgmap/ as every target below would, and
 * a native name is looked up at repology.org, which knows the packages of all
 * of them: a name with no row passes through unchanged, so only the distro's
 * own index can tell a good one from a gap.
 *
 * It cannot see a name a module puts together while it runs (it says so), a
 * dnf group, or a repository a module adds first; and it does not know which
 * branch of a module a distro takes.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <time.h>
#endif

#include "common.h"
#include "build.h"
#include "cmds.h"
#include "fetch.h"
#include "module.h"
#include "needs.h"

#define REPOLOGY "https://repology.org/"

/* Target -- a system to resolve names for: what osr_detect would export on it,
 * and its name at repology. */
typedef struct {
    const char *name;
    const char *version;
    const char *pkg;
    const char *codename;
    const char *repo;
} Target;

/* The releases test/matrix.sh installs on, the rolling and the Windows ones.
 * Newest first: where a package exists at all, the first lookup then finds the
 * project that answers for the rest. */
static const Target targets[] = {
    { "arch", NULL, "pacman", NULL, "arch" },
    { "fedora", "45", "dnf", NULL, "fedora_45" },
    { "fedora", "44", "dnf", NULL, "fedora_44" },
    { "debian", "13", "apt", "trixie", "debian_13" },
    { "debian", "12", "apt", "bookworm", "debian_12" },
    { "debian", "11", "apt", "bullseye", "debian_11" },
    { "ubuntu", "26.04", "apt", "resolute", "ubuntu_26_04" },
    { "ubuntu", "24.04", "apt", "noble", "ubuntu_24_04" },
    { "ubuntu", "22.04", "apt", "jammy", "ubuntu_22_04" },
    { "alpine", "3.25", "apk", NULL, "alpine_3_25" },
    { "void", NULL, "xbps", NULL, "void_x86_64" },
    { "gentoo", NULL, "portage", NULL, "gentoo" },
    { "termux", NULL, "termux", NULL, "termux" },
    { "windows", "11", "windows", NULL, NULL }
};
#define TARGET_COUNT (sizeof(targets) / sizeof(targets[0]))

/* Verdict -- does a name exist? UNSURE when nobody could be asked. */
typedef enum { FOUND, MISSING, UNSURE } Verdict;

/* Answer -- what one package is on one target. */
typedef struct {
    int asked; /* is the module for this target at all? */
    Verdict verdict;
    Str spec; /* the map's right-hand side, then what is wrong with it */
} Answer;

/* --- the names in a module's source -------------------------------------- */

/* blank_comments -- overwrite the comments of C source with spaces, so that a
 * name mentioned in one is not taken for a package. */
static void blank_comments(char *s) {
    int quoted = 0, comment = 0;

    for (; *s != '\0'; s++) {
        if (!comment && *s == '"' && s[-1] != '\\') quoted = !quoted;
        if (!quoted && !comment && s[0] == '/' && s[1] == '*') comment = 1;
        if (comment && s[0] == '*' && s[1] == '/') {
            s[0] = s[1] = ' ';
            comment = 0;
        }
        if (comment && *s != '\n') *s = ' ';
    }
}

/* close_of -- the character that closes the bracket at p, NULL when none
 * does. */
static const char *close_of(const char *p) {
    int depth = 0, quoted = 0;

    for (; *p != '\0'; p++) {
        if (*p == '"') quoted = !quoted;
        if (quoted) continue;
        if (*p == '(' || *p == '{') depth++;
        if ((*p == ')' || *p == '}') && --depth == 0) return p;
    }
    return NULL;
}

/* add_literals -- the words of the string literals between p and end into
 * names, the first skip literals left out and at most max taken; returns how
 * many literals were taken. */
static int add_literals(Str *names, const char *p, const char *end, int skip,
                        int max) {
    int taken = 0;
    Str text, word;

    str_initv(&text, &word, (Str *)NULL);
    while (taken < max && (p = strchr(p, '"')) != NULL && p < end) {
        const char *close = strchr(p + 1, '"');
        const char *w;

        if (close == NULL) break;
        if (skip-- <= 0) {
            str_reset(&text);
            str_add(&text, p + 1, (size_t)(close - p - 1));
            for (w = str_text(&text); next_word(&w, &word);)
                (void)add_line(names, str_text(&word));
            taken++;
        }
        p = close + 1;
    }
    str_freev(&text, &word, (Str *)NULL);
    return taken;
}

/* array_before -- the '{' of the last definition of the array called name
 * (len characters) in the source before call; NULL when there is none. */
static const char *array_before(const char *src, const char *call,
                                const char *name, size_t len) {
    const char *found = NULL;
    const char *p;

    for (p = src + 1; p + len < call; p++) {
        const char *open;
        if (strncmp(p, name, len) != 0 || p[len] != '[') continue;
        if (p[-1] != ' ' && p[-1] != '*') continue;
        open = strchr(p, '{');
        if (open != NULL && memchr(p, ';', (size_t)(open - p)) == NULL)
            found = open;
    }
    return found;
}

/* add_array -- the names in the array an install call's last argument is,
 * where the call's '(' is open; 0 when it is not an array of literals. */
static int add_array(Str *names, const char *src, const char *open) {
    const char *end = close_of(open);
    const char *arg, *array;
    size_t len;

    if (end == NULL) return 0;
    for (arg = end; arg > open && *arg != ',' && *arg != '('; arg--) {}
    for (arg++; is_space(*arg); arg++) {}
    len = strspn(arg, "abcdefghijklmnopqrstuvwxyz_0123456789");
    array = array_before(src, open, arg, len);
    if (len == 0 || array == NULL) return 0;
    return add_literals(names, array, close_of(array), 0, 1000) > 0;
}

int osr_module_packages(Str *names, Str *deps, const char *name) {
    static const char *const steps[] = { "osr_pkg_install_step(",
                                         "osr_pkg_install_step_try(",
                                         "osr_pkg_install(", NULL };
    Str path;
    char *src;
    const char *p;
    size_t i, len;
    int all = 1;

    str_init(&path);
    str_setz(&path, osr_mod_root(), "/modules/", name, ".c",
             (const char *)NULL);
    src = slurp(str_text(&path), &len);
    str_free(&path);
    if (src == NULL) return -1;
    blank_comments(src);

    for (p = src; (p = strstr(p, "OSR_PACKAGES(")) != NULL; p++)
        (void)add_literals(names, p, close_of(p), 1, 1000);
    for (p = src; (p = strstr(p, "osr_pkg_need(")) != NULL; p++)
        (void)add_literals(names, p, close_of(p), 0, 1);
    for (i = 0; steps[i] != NULL; i++)
        for (p = src; (p = strstr(p, steps[i])) != NULL; p++)
            if (!add_array(names, src, strchr(p, '('))) all = 0;
    if ((p = strstr(src, "OSR_RELEASE(")) != NULL)
        (void)add_literals(deps, p, close_of(p), 2, 1);
    free(src);
    return all;
}

/* --- asking repology ------------------------------------------------------ */

/* seen -- every answer so far. One project's names what it is called in all
 * the distros, so most lookups end here. */
static Str seen;

/* down -- repology does not answer: ask nothing more. */
static int down = 0;

/* wait_turn -- its API rules allow one request a second. */
static void wait_turn(void) {
    static int asked = 0;
    long ms = env_long("OSR_REPOLOGY_DELAY_MS", 1000);

    if (asked++ == 0 || ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    {
        struct timespec ts;
        ts.tv_sec = (time_t)(ms / 1000);
        ts.tv_nsec = (ms % 1000) * 1000000L;
        (void)nanosleep(&ts, NULL);
    }
#endif
}

/* ask -- fetch the page path of repology, with name at its end, into seen; 1
 * when it answered. It answers 404 for a name it does not know. */
static int ask(const char *path, const char *name) {
    Str url;
    int ok;

    wait_turn();
    str_init(&url);
    str_addzz(&url, "https://repology.org/", path, (const char *)NULL);
    for (; *name != '\0'; name++) {
        if (*name == '+')
            str_addz(&url, "%2B");
        else
            str_addc(&url, *name);
    }
    ok = osr_fetch_page(&seen, str_text(&url));
    str_free(&url);
    return ok;
}

/* is_gentoo_short -- is it a name with no category, which emerge finds in
 * whichever one has it? */
static int is_gentoo_short(const char *repo, const char *name) {
    return strcmp(repo, "gentoo") == 0 && strchr(name, '/') == NULL;
}

/* is_seen -- does an answer so far have a package called name in repo? Of an
 * entry its binary names count, and the source name where, as at Gentoo, that
 * is all there is. */
static int is_seen(const char *repo, const char *name) {
    const char *p = str_text(&seen);
    Str key, quoted;
    int found = 0;

    str_initv(&key, &quoted, (Str *)NULL);
    str_setz(&key, "\"repo\":\"", repo, "\"", (const char *)NULL);
    str_setz(&quoted, is_gentoo_short(repo, name) ? "/" : "\"", name, "\"",
             (const char *)NULL);
    while (!found && (p = strstr(p, str_text(&key))) != NULL) {
        const char *end = strstr(p, "\"version\"");
        const char *bin = strstr(p, "\"binname");
        const char *hit;

        if (end == NULL) end = p + strlen(p);
        if (bin != NULL && bin < end) p = bin;
        hit = strstr(p, str_text(&quoted));
        found = hit != NULL && hit < end;
        p = end;
    }
    str_freev(&key, &quoted, (Str *)NULL);
    return found;
}

/* ask_project -- the project named like the package, once per name: nearly
 * always the one that has it. */
static void ask_project(const char *name) {
    static Str asked;

    if (add_line(&asked, osr_basename(name)))
        (void)ask("api/v1/project/", osr_basename(name));
}

/* look_up -- does repo have a package called name? A refusal and a lost
 * connection look the same here, so a name is MISSING only when the service
 * still answers for another page. */
static Verdict look_up(const char *repo, const char *name) {
    Str path;
    int found;

    if (is_seen(repo, name)) return FOUND;
    if (down) return UNSURE;
    ask_project(name);
    if (is_seen(repo, name)) return FOUND;

    str_init(&path);
    str_setz(&path,
             "tools/project-by?target_page=api_v1_project&noautoresolve=on"
             "&name_type=",
             strcmp(repo, "gentoo") == 0 ? "srcname" : "binname",
             "&repo=", repo, "&name=", (const char *)NULL);
    if (is_gentoo_short(repo, name)) {
        down = !ask("api/v1/projects/?inrepo=gentoo&search=", name);
        found = is_seen(repo, name);
    } else {
        found = ask(str_text(&path), name);
        down = !found && !ask("api/v1/project/", "osr-is-repology-up");
    }
    str_free(&path);
    if (found) return FOUND;
    return down ? UNSURE : MISSING;
}

/* --- one package on one target ------------------------------------------- */

/* become -- set the facts lib/pkgmap/ is keyed by to the target's. */
static void become(const Target *t) {
    osr_setenv("OSR_PKG", t->pkg);
    osr_setenv("OSR_DISTRO", t->name);
    if (t->version != NULL)
        osr_setenv("OSR_VERSION_ID", t->version);
    else
        osr_unsetenv("OSR_VERSION_ID");
    if (t->codename != NULL)
        osr_setenv("OSR_CODENAME", t->codename);
    else
        osr_unsetenv("OSR_CODENAME");
}

/* look_up_native -- look_up on the target; Fedora's packages may also be RPM
 * Fusion's. A group ("@name") cannot be looked up. */
static Verdict look_up_native(const Target *t, const char *name) {
    Str fusion;
    Verdict v;

    if (*name == '@') return UNSURE;
    str_init(&fusion);
    str_setz(&fusion, "rpmfusion_", t->repo, (const char *)NULL);
    v = strcmp(t->pkg, "dnf") == 0 && is_seen(str_text(&fusion), name)
            ? FOUND
            : look_up(t->repo, name);
    if (v == MISSING && strcmp(t->pkg, "dnf") == 0)
        v = look_up(str_text(&fusion), name);
    str_free(&fusion);
    return v;
}

/* judge_words -- look up each native name in a->spec and say which are not
 * there. */
static void judge_words(Answer *a, const Target *t, const char *repo) {
    const char *p;
    Str words, word, lost;

    str_initv(&words, &word, &lost, (Str *)NULL);
    str_addz(&words, str_text(&a->spec));
    p = str_text(&words);
    if (repo != NULL) p = strchr(p, ':') + 1;
    while (next_word(&p, &word)) {
        Verdict v = repo != NULL ? look_up(repo, str_text(&word))
                                 : look_up_native(t, str_text(&word));
        if (v == MISSING)
            str_addzz(&lost, " ", str_text(&word), (const char *)NULL);
        if (v != FOUND && a->verdict != MISSING) a->verdict = v;
    }
    if (lost.len > 0 && strcmp(str_text(&lost) + 1, str_text(&words)) != 0)
        str_addzz(&a->spec, " (no", str_text(&lost), ")", (const char *)NULL);
    str_freev(&words, &word, &lost, (Str *)NULL);
}

/* judge -- resolve name on the target and tell whether that exists. Nothing is
 * asked about a script, a crate or a Windows manager's id. */
static void judge(Answer *a, const Target *t, const char *name) {
    const char *spec;
    int here;

    osr_pkgmap_resolve(&a->spec, name);
    spec = str_text(&a->spec);
    a->verdict = FOUND;
#ifdef _WIN32
    here = strcmp(t->pkg, "windows") == 0;
#else
    here = strcmp(t->pkg, "windows") != 0;
#endif
    if (*spec == '\0') {
        str_addz(&a->spec, "(nothing to install)");
    } else if (strncmp(spec, "source:", 7) == 0) {
        if (here && !osr_build_has(spec + 7)) {
            a->verdict = MISSING;
            str_addz(&a->spec, " (no such builder)");
        }
    } else if (strncmp(spec, "aur:", 4) == 0) {
        judge_words(a, t, "aur");
    } else if (strchr(spec, ':') != NULL) {
        a->verdict = strncmp(spec, "script:", 7) == 0 ? FOUND : UNSURE;
    } else if (strcmp(t->pkg, "windows") == 0) {
        a->verdict = MISSING;
        str_setz(&a->spec, "no row in windows.map", (const char *)NULL);
    } else {
        judge_words(a, t, NULL);
    }
}

/* --- the report ----------------------------------------------------------- */

/* add_target -- append the target to a list of them, the name left out where
 * it repeats: "debian 13, 12". */
static void add_target(Str *out, const Target *t, const Target *before) {
    int again = before != NULL && strcmp(before->name, t->name) == 0;

    if (before != NULL) str_addz(out, ", ");
    if (!again) str_addz(out, t->name);
    if (t->version != NULL)
        str_addzz(out, again ? "" : " ", t->version, (const char *)NULL);
}

/* print_answers -- one line for each different answer, with the targets that
 * share it. */
static void print_answers(Answer *answers) {
    static const char *const marks[] = { "OK", "NOK", "?" };
    static const char *const colors[] = { "OSR_GREEN", "OSR_RED",
                                          "OSR_YELLOW" };
    size_t i, k;
    Str out;

    str_init(&out);
    for (i = 0; i < TARGET_COUNT; i++) {
        Answer *a = &answers[i];
        const Target *before = NULL;

        if (!a->asked) continue;
        str_addz(&out, "  ");
        osr_mark(&out, marks[a->verdict], colors[a->verdict]);
        str_addzz(&out, str_text(&a->spec), "  <- ", (const char *)NULL);
        for (k = i; k < TARGET_COUNT; k++) {
            Answer *b = &answers[k];
            if (!b->asked || b->verdict != a->verdict
                || strcmp(str_text(&b->spec), str_text(&a->spec)) != 0)
                continue;
            add_target(&out, &targets[k], before);
            before = &targets[k];
            if (k > i) b->asked = 0;
        }
        str_addc(&out, '\n');
    }
    out_flush(&out);
    str_free(&out);
}

/* wanted -- does module install the package on the target become() has set?
 * The dependency of a release (is_dep) counts only where that release is what
 * installs the module. */
static int wanted(const char *module, const Target *t, int is_dep) {
    int windows = strcmp(t->pkg, "windows") == 0;
    Str spec;
    int yes;

    if (!(osr_module_systems(module) & (windows ? OSR_WINDOWS : OSR_POSIX)))
        return 0;
    if (!osr_needs_distro(module, strcmp(t->pkg, "apk") != 0
                                      && strcmp(t->pkg, "termux") != 0))
        return 0;
    if (!is_dep) return 1;
    str_init(&spec);
    osr_pkgmap_resolve(&spec, module);
    yes = !windows && strncmp(str_text(&spec), "source:", 7) == 0;
    str_free(&spec);
    return yes;
}

/* check_package -- resolve, look up and print one package; the module its
 * provider needs goes into modules. Returns 1 when some target has no such
 * name. */
static int check_package(const char *module, const char *name, int is_dep,
                         Str *modules) {
    Answer answers[TARGET_COUNT];
    size_t i;
    int missing = 0;

    printf("%s\n", name);
    fflush(stdout);
    for (i = 0; i < TARGET_COUNT; i++) {
        const char *needed;

        str_init(&answers[i].spec);
        become(&targets[i]);
        answers[i].asked = wanted(module, &targets[i], is_dep);
        if (!answers[i].asked) continue;
        judge(&answers[i], &targets[i], name);
        if (answers[i].verdict == MISSING) missing = 1;
        needed = osr_pkg_module(str_text(&answers[i].spec));
        if (needed != NULL) (void)add_line(modules, needed);
    }
    print_answers(answers);
    for (i = 0; i < TARGET_COUNT; i++) str_free(&answers[i].spec);
    return missing;
}

/* check_module -- check_package for everything module installs. */
static int check_module(const char *module, Str *modules) {
    Str names, deps, word;
    const char *p;
    int all, missing = 0;

    str_initv(&names, &deps, &word, (Str *)NULL);
    all = osr_module_packages(&names, &deps, module);
    if (all < 0) osr_die("cannot read modules/%s.c", module);
    if (!all)
        osr_warnf("%s picks some packages while it runs: those are not here",
                  module);
    if (names.len == 0)
        osr_infof("modules/%s.c installs no package by name", module);
    for (p = str_text(&names); next_word(&p, &word);)
        missing |= check_package(module, str_text(&word), 0, modules);
    for (p = str_text(&deps); next_word(&p, &word);)
        missing |= check_package(module, str_text(&word), 1, modules);
    str_freev(&names, &deps, &word, (Str *)NULL);
    return missing;
}

int osr_module_check(const char *module) {
    Str modules;
    Line line;
    size_t pos = 0;
    int missing = 0;

    str_init(&modules);
    (void)add_line(&modules, module);
    /* The list grows while it is read; a module is on it once, so a loop
     * cannot keep it growing. */
    while (next_line(str_text(&modules), modules.len, &pos, &line)) {
        Str name;

        str_init(&name);
        str_add(&name, line.start, line.len);
        if (pos > strlen(module) + 1)
            printf("\nneeded module: %s\n", str_text(&name));
        osr_needs_modules(&modules, str_text(&name), NEED_OK);
        missing |= check_module(str_text(&name), &modules);
        str_free(&name);
    }
    if (down)
        osr_warn("repology.org does not answer: names marked ? are unchecked");
    str_freev(&modules, &seen, (Str *)NULL);
    return missing;
}
