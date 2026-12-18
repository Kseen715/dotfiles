/* lib/apply.c -- the theme-only apply. See lib/apply.h.
 *
 * The whole unit is os-common except for run_layer, which forks; the reason
 * that one function has two bodies is stated at it.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "module.h"

#include "apply.h"
#include "cmds.h"
#include "reload.h"
#include "config.h"

/* def_name -- append the name a column-0 C definition line declares; 0 when
 * the line is not one. A prototype ends in `;` and a call is indented, so
 * neither is mistaken for a definition. */
static int def_name(Str *out, const Line *line) {
    const char *p = line->start;
    const char *end = line->start + line->len;
    const char *open;
    const char *name_end;
    const char *name;

    if (p >= end) return 0;
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_'))
        return 0;
    while (end > p && is_space(end[-1])) end--;
    if (end == p) return 0;
    /* `,` or `)` ends the first line of a definition whose parameter list is
     * split across lines. */
    if (end[-1] != '{' && end[-1] != ',' && end[-1] != ')') return 0;

    open = NULL;
    for (name_end = p; name_end < end; name_end++)
        if (*name_end == '(') {
            open = name_end;
            break;
        }
    if (open == NULL) return 0;

    name_end = open;
    while (name_end > p && is_space(name_end[-1])) name_end--;
    name = name_end;
    while (name > p
           && ((name[-1] >= 'A' && name[-1] <= 'Z')
               || (name[-1] >= 'a' && name[-1] <= 'z')
               || (name[-1] >= '0' && name[-1] <= '9') || name[-1] == '_'))
        name--;
    if (name == name_end) return 0;
    str_add(out, name, (size_t)(name_end - name));
    return 1;
}

/* line_has_call -- is `needle` called on this line? The line is not
 * NUL-terminated, so no strstr; a match right after a double quote is the
 * needle inside a string literal, such as the one in scan_verbs. A comment
 * here must not spell the needle with its parenthesis. */
static int line_has_call(const Line *line, const char *needle) {
    size_t n = strlen(needle);
    size_t i;
    if (n > line->len) return 0;
    for (i = 0; i + n <= line->len; i++) {
        if (memcmp(line->start + i, needle, n) != 0) continue;
        if (i > 0 && line->start[i - 1] == '"') continue;
        return 1;
    }
    return 0;
}

/* cmp_str -- byte order, so a sorted listing is the same on every system. */
static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* out_has -- is name already one of the lines in out? */
static int out_has(const Str *out, const char *name) {
    size_t pos = 0;
    Line l;
    size_t n = strlen(name);

    while (next_line(str_text(out), out->len, &pos, &l))
        if (l.len == n && memcmp(l.start, name, n) == 0) return 1;
    return 0;
}

/* add_sorted -- append the lines of `lines` to out in byte order, keeping only
 * those keep() accepts when keep is not NULL. Splits `lines` in place. */
static void add_sorted(Str *out, Str *lines, int (*keep)(const char *)) {
    char **names;
    char *p;
    size_t n = 0, i;

    names = (char **)malloc((lines->len + 1) * sizeof *names);
    if (names == NULL) osr_die_oom();
    for (p = lines->p; p != NULL && *p != '\0';) {
        char *nl = strchr(p, '\n');
        if (nl != NULL) *nl = '\0';
        names[n++] = p;
        if (nl == NULL) break;
        p = nl + 1;
    }
    qsort(names, n, sizeof *names, cmp_str);
    for (i = 0; i < n; i++)
        if (keep == NULL || keep(names[i]))
            str_addzz(out, names[i], "\n", (const char *)NULL);
    free(names);
}

/* scan_verbs -- append to found, once each, the functions of one source file
 * that ask osr_theme_only before acting. */
static void scan_verbs(Str *found, const char *path) {
    Str current;
    char *buf;
    size_t len = 0;
    size_t pos = 0;
    Line line;

    buf = slurp(path, &len);
    if (buf == NULL) return;

    str_init(&current);
    while (next_line(buf, len, &pos, &line)) {
        Str name;
        str_init(&name);
        if (def_name(&name, &line)) {
            str_reset(&current);
            str_add(&current, str_text(&name), name.len);
        } else if (current.len > 0 && line_has_call(&line, "osr_theme_only(")) {
            if (!out_has(found, str_text(&current)))
                str_addzz(found, str_text(&current), "\n", (const char *)NULL);
            str_reset(&current);
        }
        str_free(&name);
    }
    str_free(&current);
    free(buf);
}

void osr_apply_verbs(Str *out) {
    Str dir, list, found;
    size_t at = 0;
    Line file;

    str_initv(&dir, &list, &found, (Str *)NULL);
    str_addzz(&dir, osr_mod_root(), "/lib", (const char *)NULL);
    /* osr_list_dir rather than readdir: MSVC has no <dirent.h>. It strips the
     * ".c", which is put back to name the file to read. */
    osr_list_dir(&list, str_text(&dir), NULL, ".c");

    while (next_line(str_text(&list), list.len, &at, &file)) {
        Str path;
        str_init(&path);
        str_add(&path, str_text(&dir), dir.len);
        str_addc(&path, '/');
        str_add(&path, file.start, file.len);
        str_addz(&path, ".c");
        scan_verbs(&found, str_text(&path));
        str_free(&path);
    }

    add_sorted(out, &found, NULL);
    str_freev(&found, &list, &dir, (Str *)NULL);
}

/* --- the apply itself ---------------------------------------------------- */

/* run_layer -- one module's theme pass, its output on the run log; 1 when it
 * succeeded. On POSIX it forks, so a module's osr_die ends only its layer.
 * Windows has no fork: the layer runs in process and an osr_die ends the
 * apply, survivable because every mutating verb is neutralized and what is
 * left, file copying, warns rather than dies. */
static int run_layer(const char *name) {
#ifndef _WIN32
    pid_t pid;

    pid = osr_fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        /* stdout to the log, stderr left on the terminal: a layer's per-file
         * chatter would bury the apply's own lines, but a warning is the one
         * thing the user has to act on, and the log is only mentioned when a
         * layer failed. */
        int fd = open(env_str("OSR_LOG", "/dev/null"),
                      O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            (void)dup2(fd, 1);
            if (fd > 2) close(fd);
        }
        _exit(osr_module_run(name, 1) ? 0 : 1);
    }
    return osr_wait(pid) == 0;
#else
    return osr_module_run(name, 1);
#endif
}

/* export_rice -- OSR_RICE, and OSR_RICE_DIR when a rice is recorded, for the
 * modules the apply runs. */
static void export_rice(const char *rice) {
    Str dir;

    osr_setenv("OSR_RICE", rice);
    if (rice[0] == '\0') return;
    str_init(&dir);
    str_addzz(&dir, env_str("OSR_ROOT", "."), "/rices/", rice,
              (const char *)NULL);
    osr_setenv("OSR_RICE_DIR", str_text(&dir));
    str_free(&dir);
}

/* announce -- start the step counter at 0 of total and say which theme is
 * applied over which rice. */
static void announce(const char *rice, size_t total) {
    Str msg;
    char num[32];

    sprintf(num, "%lu", (unsigned long)total);
    osr_setenv("OSR_STEP_TOTAL", num);
    osr_setenv("OSR_STEP_N", "0");

    str_init(&msg);
    str_addzz(&msg, "applying theme '", env_str("OSR_THEME", ""), "'",
              (const char *)NULL);
    if (rice[0] != '\0')
        str_addzz(&msg, " over rice '", rice, "'", (const char *)NULL);
    str_addz(&msg, " (");
    str_addl(&msg, (long)total);
    str_addz(&msg, " layers)");
    osr_info(str_text(&msg));
    str_free(&msg);
}

/* run_layers -- run_layer for each module in mods, one per line, counted as
 * steps. A failing layer is warned about and skipped. */
static void run_layers(const Str *mods) {
    size_t pos = 0, n = 0;
    Line line;
    char num[32];
    char prefix[32];

    while (next_line(str_text(mods), mods->len, &pos, &line)) {
        Str mod;
        if (line.len == 0) continue;
        n++;
        sprintf(num, "%lu", (unsigned long)n);
        osr_setenv("OSR_STEP_N", num);
        str_init(&mod);
        str_add(&mod, line.start, line.len);
        osr_debugf("%slayer: %s", osr_step_prefix(prefix, sizeof(prefix)),
                   str_text(&mod));
        if (!run_layer(str_text(&mod)))
            osr_warnf("layer '%s' failed - skipped (see %s)", str_text(&mod),
                      env_str("OSR_LOG", "the run log"));
        str_free(&mod);
    }
}

int osr_apply_theme(const char *name) {
    Str rice, mods;
    size_t pos = 0;
    size_t total = 0;
    Line line;
    char stamp[32];

    osr_resolve_theme(name);
    osr_set_theme_only(1);

    str_initv(&rice, &mods, (Str *)NULL);
    osr_state_get(&rice, "rice");
    export_rice(str_text(&rice));

    osr_theme_modules(&mods, str_text(&rice));
    while (next_line(str_text(&mods), mods.len, &pos, &line))
        if (line.len > 0) total++;
    announce(str_text(&rice), total);
    run_layers(&mods);

    (void)osr_apply_theme_configs();
    (void)osr_apply_wallpaper();
    (void)osr_state_set("theme", env_str("OSR_THEME", ""));
    sprintf(stamp, "%ld", (long)time(NULL));
    (void)osr_state_set("applied", stamp);
    str_freev(&mods, &rice, (Str *)NULL);
    return 1;
}

/* add_manifest -- append the themable modules a rice manifest names, in its
 * order. */
static void add_manifest(Str *out, const char *path) {
    Str lines;
    size_t pos = 0;
    Line line;

    str_init(&lines);
    osr_theme_read_lines(&lines, path);
    while (next_line(str_text(&lines), lines.len, &pos, &line)) {
        Str name;
        if (memchr(line.start, ':', line.len) != NULL)
            continue; /* require: / theme: / themes: are not modules */
        str_init(&name);
        str_add(&name, line.start, line.len);
        if (osr_module_themable(str_text(&name))) {
            str_add(out, str_text(&name), name.len);
            str_addc(out, '\n');
        }
        str_free(&name);
    }
    str_free(&lines);
}

/* add_installed -- append the themable modules this machine has had installed
 * (osr_installed_get) that out does not already hold. A theme repaints those
 * as well as the manifest's, and a module listed twice would run twice. */
static void add_installed(Str *out) {
    Str installed;
    size_t pos = 0;
    Line l;

    str_init(&installed);
    osr_installed_get(&installed);
    while (next_line(str_text(&installed), installed.len, &pos, &l)) {
        Str name;
        if (l.len == 0) continue;
        str_init(&name);
        str_add(&name, l.start, l.len);
        if (osr_module_themable(str_text(&name))
            && !out_has(out, str_text(&name))) {
            str_add(out, str_text(&name), name.len);
            str_addc(out, '\n');
        }
        str_free(&name);
    }
    str_free(&installed);
}

void osr_theme_modules(Str *out, const char *rice) {
    Str list;
    char *buf = NULL;
    size_t len = 0;

    str_init(&list);
    if (rice != NULL && rice[0] != '\0') {
        str_addzz(&list, osr_mod_root(), "/rices/", rice, "/rice.list",
                  (const char *)NULL);
        buf = slurp(str_text(&list), &len);
    }

    if (buf != NULL) {
        free(buf);
        add_manifest(out, str_text(&list));
        add_installed(out);
    } else {
        Str reg;
        str_init(&reg);
        osr_module_names(&reg);
        add_sorted(out, &reg, osr_module_themable);
        str_free(&reg);
    }
    str_free(&list);
}

/* apply_usage -- the `osr apply` help, on stderr; returns 2. */
static int apply_usage(void) {
    fputs("usage: osr apply <subcommand> [args]\n\n", stderr);
    fputs(
        "  verbs               every mutating verb a theme apply neutralizes\n",
        stderr);
    fputs("  modules [rice]      the modules that carry a theme layer\n",
          stderr);
    fputs("  theme [name]        apply a theme only: layers, no packages\n",
          stderr);
    return 2;
}

int osr_apply_main(int argc, char **argv) {
    Str out;

    if (argc < 2) return apply_usage();

    str_init(&out);
    if (strcmp(argv[1], "verbs") == 0 && argc == 2) {
        osr_apply_verbs(&out);
    } else if (strcmp(argv[1], "modules") == 0 && argc <= 3) {
        osr_theme_modules(&out, argc == 3 ? argv[2] : "");
    } else if (strcmp(argv[1], "theme") == 0 && argc <= 3) {
        /* Reload too: a running GTK app re-reads gtk.css only when told
         * to, so an apply without it looks like it did nothing. The runner's
         * --theme-only path reloads for itself. */
        int ok;
        str_free(&out);
        ok = osr_apply_theme(argc == 3 ? argv[2] : "");
        (void)osr_reload_all();
        return ok ? 0 : 1;
    } else {
        str_free(&out);
        return apply_usage();
    }
    fwrite(str_text(&out), 1, out.len, stdout);
    str_free(&out);
    return 0;
}
