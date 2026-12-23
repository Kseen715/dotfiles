/* lib/preflight.c -- the rice preconditions; `osr preflight`. See
 * lib/preflight.h.
 *
 * Only the spelling of a require: line is here; the facts and the comparing
 * are lib/needs.c's, shared with the modules' own needs.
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
#include "needs.h"
#include "preflight.h"

int osr_preflight_check(const char *predicate) {
    size_t n = strcspn(predicate, ":=!<>");
    size_t ops = strspn(predicate + n, "=!<>");
    Str fact, op;
    int met;

    str_initv(&fact, &op, (Str *)NULL);
    str_add(&fact, predicate, n);
    str_add(&op, predicate + n, ops);
    if (ops == 0) {
        str_addz(&op, "==");
        if (predicate[n] == ':') n++;
    }
    met = osr_need_met(str_text(&fact), str_text(&op), predicate + n + ops);
    str_freev(&fact, &op, (Str *)NULL);
    return met;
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
