/* lib/preflight.c -- the rice preconditions; `osr preflight`. See
 * lib/preflight.h.
 *
 * Portable: every predicate asks about the detected facts or whether a path
 * exists, answered the same way wherever this runs.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <stdio.h>
#include <string.h>

#include "module.h"

#include "cmds.h"
#include "preflight.h"

/* env_eq -- 1 when the named detection variable holds exactly value; unset
 * reads as "". */
static int env_eq(const char *name, const char *value) {
    return strcmp(env_str(name, ""), value) == 0;
}

/* gpu_present -- 1 when detection counted a GPU (the answer on a system with
 * no /dev/dri) or a renderD* node sits under OSR_DRI, default /dev/dri: the
 * render nodes, not card* (a headless framebuffer has one too). */
static int gpu_present(void) {
    Str dir, names;
    size_t pos = 0;
    Line line;
    int found = 0;

    if (env_long("OSR_GPU_COUNT", 0) > 0) return 1;

    str_init(&dir);
    str_addz(&dir, env_str("OSR_DRI", "/dev/dri"));
    str_init(&names);
    osr_list_dir(&names, str_text(&dir), NULL, NULL);
    while (!found && next_line(str_text(&names), names.len, &pos, &line))
        if (line.len > 7 && memcmp(line.start, "renderD", 7) == 0) found = 1;
    str_freev(&names, &dir, (Str *)NULL);
    return found;
}

/* any_branch -- predicate's `|`-separated values, each checked with the tag
 * re-attached (`distro:void`); 1 when any holds. colon is predicate's ':'. */
static int any_branch(const char *predicate, const char *colon) {
    Str branch;
    const char *p = colon + 1;
    int ok = 0;

    str_init(&branch);
    while (*p != '\0' && !ok) {
        const char *bar = strchr(p, '|');
        size_t n = (bar != NULL) ? (size_t)(bar - p) : strlen(p);
        if (n > 0) {
            str_reset(&branch);
            str_add(&branch, predicate, (size_t)(colon - predicate) + 1);
            str_add(&branch, p, n);
            ok = osr_preflight_check(str_text(&branch));
        }
        p = (bar != NULL) ? bar + 1 : p + n;
    }
    str_free(&branch);
    return ok;
}

int osr_preflight_check(const char *predicate) {
    const char *colon = strchr(predicate, ':');
    const char *val = (colon != NULL) ? colon + 1 : "";

    if (colon != NULL && strchr(val, '|') != NULL)
        return any_branch(predicate, colon);

    if (strncmp(predicate, "arch:", 5) == 0)
        return env_eq("OSR_ARCH", val) || env_eq("OSR_ARCH_DEB", val);
    if (strncmp(predicate, "init:", 5) == 0) return env_eq("OSR_INIT", val);
    if (strncmp(predicate, "distro:", 7) == 0) return env_eq("OSR_DISTRO", val);
    if (strncmp(predicate, "release:", 8) == 0)
        return env_eq("OSR_CODENAME", val) || env_eq("OSR_VERSION_ID", val);
    if (strncmp(predicate, "cmd:", 4) == 0) return osr_have_cmd(val);
    if (strcmp(predicate, "gpu:present") == 0) return gpu_present();

    osr_warnf("unknown require predicate '%s' - ignoring", predicate);
    return 1;
}

void osr_preflight(const char *const preds[]) {
    size_t i;
    for (i = 0; preds[i] != NULL; i++) {
        if (preds[i][0] == '\0') continue;
        if (osr_preflight_check(preds[i])) {
            osr_infof("require %s - ok", preds[i]);
        } else {
            osr_die(
                "rice needs '%s' (detected: arch=%s init=%s distro=%s gpu=%s)",
                preds[i], env_str("OSR_ARCH", ""), env_str("OSR_INIT", ""),
                env_str("OSR_DISTRO", ""), env_str("OSR_GPU_COUNT", "0"));
        }
    }
}

/* preflight_usage -- `osr preflight`'s usage on stderr; returns exit status
 * 2. */
static int preflight_usage(void) {
    fputs("usage: osr preflight <predicate>...\n", stderr);
    fputs(
        "       osr preflight check <predicate>   exit 0 when the host satisfies it\n",
        stderr);
    return 2;
}

int osr_preflight_main(int argc, char **argv) {
    if (argc < 2) return preflight_usage();

    if (strcmp(argv[1], "check") == 0 && argc == 3)
        return osr_preflight_check(argv[2]) ? 0 : 1;

    osr_preflight((const char *const *)&argv[1]);
    return 0;
}
