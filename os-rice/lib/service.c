/* lib/service.c -- enable a service under whatever init this machine runs;
 * `osr service`. See lib/service.h.
 *
 * The servicemap lookup is shared; only enabling and disabling have two
 * bodies. The Windows one is short because there is one service manager, and
 * lib/servicemap/ has no windows.map because a Windows service's name is the
 * name you use.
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

#include "service.h"
#include "cmds.h"
#include "module.h"
#include "elevate.h"

/* map_line_value -- if line is `<key> = <value>`, append the value to out and
 * return 1. Leading space is skipped, a trailing ` #comment` is dropped, and
 * both ends of the value are trimmed. */
static int map_line_value(Str *out, const Line *line, const char *key) {
    const char *p = line->start;
    const char *end = line->start + line->len;
    size_t key_len = strlen(key);
    const char *val;
    const char *val_end;
    const char *hash;

    while (p < end && is_space(*p)) p++;
    if ((size_t)(end - p) < key_len || strncmp(p, key, key_len) != 0) return 0;
    p += key_len;
    while (p < end && is_space(*p)) p++;
    if (p >= end || *p != '=') return 0;
    p++;

    /* A # counts as a comment only when spaced off, so a value may contain
     * one. */
    val = p;
    val_end = end;
    for (hash = val; hash + 1 < end; hash++) {
        if (is_space(*hash) && hash[1] == '#') {
            val_end = hash;
            break;
        }
    }
    while (val < val_end && is_space(*val)) val++;
    while (val_end > val && is_space(val_end[-1])) val_end--;
    str_add(out, val, (size_t)(val_end - val));
    return 1;
}

void osr_service_resolve(Str *out, const char *name) {
    Str path;
    int which;

    str_init(&path);
    for (which = 0; which < 2; which++) {
        char *buf;
        size_t len;
        size_t pos = 0;
        Line line;

        str_setz(&path, env_str("OSR_LIB", "lib"), "/servicemap/",
                 (const char *)NULL);
        if (which == 0) {
            str_addzz(&path, env_str("OSR_INIT", ""), ".map",
                      (const char *)NULL);
        } else {
            str_addz(&path, "any.map");
        }
        buf = slurp(str_text(&path), &len);
        if (buf == NULL) continue;
        while (next_line(buf, len, &pos, &line)) {
            if (map_line_value(out, &line, name)) {
                free(buf);
                str_free(&path);
                return;
            }
        }
        free(buf);
    }
    str_free(&path);
    str_addz(out, name);
}

/* run4 -- argv of up to four words (a NULL word ends it early) through run;
 * 1 when it exited 0. */
static int run4(int (*run)(char *const argv[]), const char *a, const char *b,
                const char *c, const char *d) {
    char *argv[5];
    argv[0] = (char *)a;
    argv[1] = (char *)b;
    argv[2] = (char *)c;
    argv[3] = (char *)d;
    argv[4] = NULL;
    return run(argv) == 0;
}

#ifdef _WIN32

/* is_admin_or_warn -- 1 when this process may change services; otherwise
 * warns that svc was skipped. */
static int is_admin_or_warn(const char *svc) {
    if (osr_is_admin()) return 1;
    osr_warnf(
        "service '%s': changing a service needs Administrator rights -- skipped",
        svc);
    return 0;
}

int osr_service_enable(const char *name) {
    Str svc;
    int ok = 0;

    if (osr_theme_only()) return osr_theme_only_skip("enable_service");

    str_init(&svc);
    osr_service_resolve(&svc, name);
    if (is_admin_or_warn(str_text(&svc))) {
        /* sc parses `option= value`, the space after the '=' included. */
        ok = run4(osr_run_quiet, "sc", "config", svc.p, "start= auto");
        if (!ok)
            osr_warnf("service '%s': could not set it to start automatically",
                      str_text(&svc));
        /* Already running exits non-zero, and is the state asked for. */
        (void)run4(osr_run_quiet, "sc", "start", svc.p, NULL);
    }
    str_free(&svc);
    return ok;
}

int osr_service_disable(const char *name) {
    Str svc;
    int ok = 0;

    if (osr_theme_only()) return osr_theme_only_skip("disable_service");

    str_init(&svc);
    osr_service_resolve(&svc, name);
    if (is_admin_or_warn(str_text(&svc))) {
        /* Stopped first: disabling a running service changes nothing until
         * the next boot. Not running exits non-zero, the state asked for. */
        (void)run4(osr_run_quiet, "sc", "stop", svc.p, NULL);
        ok = run4(osr_run_quiet, "sc", "config", svc.p, "start= disabled");
        if (!ok)
            osr_warnf("service '%s': could not disable it", str_text(&svc));
    }
    str_free(&svc);
    return ok;
}

#else /* !_WIN32 */

/* runit_link -- the service-dir link that enables svc under runit, appended
 * to out. */
static void runit_link(Str *out, const char *svc) {
    str_addzz(out, env_str("OSR_SERVICE_DIR", "/var/service"), "/", svc,
              (const char *)NULL);
}

/* runit_enable -- link /etc/sv/<svc> into the service dir unless it is there.
 * A package that ships no runit service warns and counts as done: ln -s would
 * succeed and leave a dangling link runsvdir complains about forever. 0 only
 * when ln failed. */
static int runit_enable(const char *svc) {
    Str sv, run;
    int ok = 1;

    str_initv(&sv, &run, (Str *)NULL);
    str_addzz(&sv, env_str("OSR_SV_DIR", "/etc/sv"), "/", svc,
              (const char *)NULL);
    runit_link(&run, svc);
    if (!dir_exists(str_text(&sv)))
        osr_warnf("no %s - skipping (package ships no runit service)",
                  str_text(&sv));
    else if (!file_exists(str_text(&run)) && !dir_exists(str_text(&run)))
        ok = run4(osr_run_root, "ln", "-s", str_text(&sv), str_text(&run));
    str_freev(&sv, &run, (Str *)NULL);
    return ok;
}

/* runit_disable -- remove svc's service-dir link, dangling or not; 1 when it
 * is gone, which includes never having been there. */
static int runit_disable(const char *svc) {
    Str run;
    int ok = 1;

    str_init(&run);
    runit_link(&run, svc);
    if (osr_path_taken(str_text(&run)))
        ok = run4(osr_run_root, "rm", "-f", str_text(&run), NULL);
    str_free(&run);
    return ok;
}

int osr_service_enable(const char *name) {
    Str svc;
    const char *init = env_str("OSR_INIT", "");
    const char *s;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("enable_service");

    str_init(&svc);
    osr_service_resolve(&svc, name);
    s = str_text(&svc);
    if (strcmp(init, "systemd") == 0) {
        if (run4(osr_run_quiet, "systemctl", "is-enabled", s, NULL)
            && run4(osr_run_quiet, "systemctl", "is-active", s, NULL))
            osr_infof("%s already enabled + running - skipping", s);
        else
            ok = run4(osr_run_root, "systemctl", "enable", "--now", s);
    } else if (strcmp(init, "openrc") == 0) {
        (void)run4(osr_run_root, "rc-update", "add", s, "default");
        ok = run4(osr_run_root, "rc-service", s, "start", NULL);
    } else if (strcmp(init, "runit") == 0) {
        ok = runit_enable(s);
    } else if (strcmp(init, "sysvinit") == 0) {
        (void)run4(osr_run_root, "update-rc.d", s, "enable", NULL);
        ok = run4(osr_run_root, "service", s, "start", NULL);
    } else {
        osr_warnf("enable_service: unknown init '%s' - skipping %s", init, s);
    }
    str_free(&svc);
    return ok;
}

int osr_service_disable(const char *name) {
    Str svc;
    const char *init = env_str("OSR_INIT", "");
    const char *s;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("disable_service");

    str_init(&svc);
    osr_service_resolve(&svc, name);
    s = str_text(&svc);
    if (strcmp(init, "systemd") == 0) {
        if (!run4(osr_run_quiet, "systemctl", "is-enabled", s, NULL))
            osr_infof("%s already disabled - skipping", s);
        else
            ok = run4(osr_run_root, "systemctl", "disable", "--now", s);
    } else if (strcmp(init, "openrc") == 0) {
        (void)run4(osr_run_root, "rc-service", s, "stop", NULL);
        ok = run4(osr_run_root, "rc-update", "del", s, "default");
    } else if (strcmp(init, "runit") == 0) {
        ok = runit_disable(s);
    } else if (strcmp(init, "sysvinit") == 0) {
        (void)run4(osr_run_root, "service", s, "stop", NULL);
        ok = run4(osr_run_root, "update-rc.d", s, "disable", NULL);
    } else {
        osr_warnf("disable_service: unknown init '%s' - skipping %s", init, s);
    }
    str_free(&svc);
    return ok;
}

#endif /* _WIN32 */

/* service_usage -- `osr service`'s usage on stderr; returns exit status 2. */
static int service_usage(void) {
    fputs("usage: osr service <subcommand> [args]\n\n", stderr);
    fputs("  resolve <name>   this init's real unit name\n", stderr);
    fputs("  enable <name>    enable + start now\n", stderr);
    fputs("  disable <name>   stop + disable\n", stderr);
    return 2;
}

int osr_service_main(int argc, char **argv) {
    if (argc < 2) return service_usage();

    if (strcmp(argv[1], "resolve") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_service_resolve(&out, argv[2]);
        /* No trailing newline: callers read this through `$( )`. */
        fputs(str_text(&out), stdout);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "enable") == 0 && argc == 3)
        return osr_service_enable(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "disable") == 0 && argc == 3)
        return osr_service_disable(argv[2]) ? 0 : 1;

    return service_usage();
}
