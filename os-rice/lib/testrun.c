/* lib/testrun.c -- `osr test-run`: the fast, no-container test suite.
 *
 *   <lint>            test/lint.sh, run first, failure is not fatal
 *   C unit tests:     ./build/nob test -- every test under test/unit_c/,
 *                     built and run by the build system that owns them
 *   ALL GREEN         or SOME FAILED, and the exit status to match
 *
 * Takes the test directory as its one argument, so test/unit_c/testrun_test.c
 * can run it against a tree of fixture tests.
 *
 * The palette comes from the environment (osr's startup_env decides it against
 * the real terminal). A test blanks OSR_* so the code under test prints plain
 * text; the decision reaches test/harness.c's ok/FAIL lines under a name of
 * its own, OSR_TEST_COLOR, exported from here.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "common.h"
#include "cmds.h"

#include <sys/wait.h>
#include <unistd.h>

/* colored -- print text in a palette color, then the reset, and flush: the
 * runner's lines interleave with its children's output. */
static void colored(const char *color_env, const char *text) {
    Str out;
    str_init(&out);
    if (!expand_b(&out, color(color_env))) {
        str_addz(&out, text);
        if (!expand_b(&out, color("OSR_NC"))) str_addc(&out, '\n');
    }
    out_flush(&out);
    str_free(&out);
}

/* run_prog -- run `prog arg` (prog looked up on PATH unless it has a slash)
 * in dir, or here when dir is NULL; returns its exit status, 1 when it could
 * not be started. A fork and exec, not system(): no shell in the middle whose
 * own diagnostics could reach the output. */
static int run_prog(const char *prog, const char *arg, const char *dir) {
    pid_t pid;
    int rc;

    pid = osr_fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        if (dir != NULL && chdir(dir) != 0) _exit(127);
        execlp(prog, prog, arg, (char *)NULL);
        _exit(127);
    }
    rc = osr_wait(pid);
    return rc < 0 ? 1 : rc;
}

int osr_testrun_main(int argc, char **argv) {
    const char *here;
    Str path, nob, nobsrc;
    int rc = 0;

    if (argc != 2) {
        fputs("usage: osr test-run <test-dir>\n", stderr);
        return 2;
    }
    here = argv[1];

    if (setenv("OSR_TEST_COLOR", env_is_set("OSR_GREEN") ? "1" : "", 1) != 0)
        return 1;

    str_initv(&path, &nob, &nobsrc, (Str *)NULL);
    str_addzz(&path, here, "/lint.sh", (const char *)NULL);
    if (run_prog("sh", str_text(&path), NULL) != 0) rc = 1;

    /* nob owns the compiler choice and the dependency tracking. `here` is
     * <root>/test. A tree with no nob.c has no C tests, and says nothing. */
    str_setz(&path, here, "/..", (const char *)NULL);
    str_addzz(&nob, str_text(&path), "/build/nob", (const char *)NULL);
    str_addzz(&nobsrc, str_text(&path), "/nob.c", (const char *)NULL);
    if (access(str_text(&nobsrc), R_OK) == 0
        && access(str_text(&nob), X_OK) == 0) {
        fputc('\n', stdout);
        colored("OSR_CYAN", "C unit tests:");
        if (run_prog(str_text(&nob), "test", str_text(&path)) != 0) rc = 1;
    }
    str_freev(&path, &nob, &nobsrc, (Str *)NULL);

    fputc('\n', stdout);
    colored(rc == 0 ? "OSR_GREEN" : "OSR_RED",
            rc == 0 ? "ALL GREEN" : "SOME FAILED");
    return rc;
}
