/* modules/osrvv.c -- osrvv: the version probe the starship prompt runs.
 *
 * osrvv/osrvv.c in the dotfiles is a standalone C89 program that prints one
 * toolchain's version in the form the prompt renders: `osrvv c` ->
 * "v15.2.0-gcc v20.1.0-clang". This module is its build: one cc invocation
 * onto PATH, on either system. A program, not a `command = "... | sed ..."`
 * one-liner, because starship runs those through `sh -c` on POSIX and
 * `cmd /C` on Windows, so no one string serves both.
 *
 * The starship module needs this one, since starship.toml is what runs osrvv;
 * `osr module osrvv` rebuilds it alone after an edit to osrvv.c.
 *
 * Where the binary goes is the one difference between the systems: POSIX
 * reuses ~/.local/bin, already on PATH through zsh/rc.d/00-env.zsh; Windows
 * has no such convention, so it goes to os-rice's %LOCALAPPDATA%\osr\bin,
 * where every `source:` builder installs, and this module puts that on PATH.
 *
 * Rebuilt on every run, to stay in step with osrvv.c. A box with no C
 * compiler is not an error: the prompt shows no versions there.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#ifdef _WIN32
#include "../lib/build.h"
#endif

#include <stddef.h>
#include <stdio.h>

OSR_MODULE("osrvv", osrvv, OSR_BOTH, NOT_THEMABLE)

/* osrvv_dir -- append the directory osrvv belongs in, one the prompt's shell
 * already searches, to out. 0 when it cannot be resolved (Windows). */
static int osrvv_dir(Str *out) {
#ifdef _WIN32
    char dir[OSR_PATH_MAX];
    if (!osr_bin_dir("osrvv", dir, sizeof(dir))) return 0;
    str_addz(out, dir);
    return 1;
#else
    str_addzz(out, osr_mod_home(), "/.local/bin", (const char *)NULL);
    return 1;
#endif
}

/* find_cc -- the first of cc, gcc, clang on PATH, NULL when none is. */
static const char *find_cc(void) {
    static const char *const ccs[] = { "cc", "gcc", "clang", NULL };
    int i;

    for (i = 0; ccs[i] != NULL; i++)
        if (osr_have_cmd(ccs[i])) return ccs[i];
    return NULL;
}

/* compile -- create bin, then `cc -O2 -std=c89 -o dst src` as the riced
 * account in a step. 1 on success. */
static int compile(const char *cc, const char *bin, const char *src,
                   const char *dst) {
    char *argv[7];

    if (!osr_mkdir_p(bin)) return 0;
    argv[0] = (char *)cc;
    argv[1] = (char *)"-O2";
    argv[2] = (char *)"-std=c89";
    argv[3] = (char *)"-o";
    argv[4] = (char *)dst;
    argv[5] = (char *)src;
    argv[6] = NULL;
    return osr_run_step_user(
        "Building osrvv (toolchain versions for the prompt)", argv);
}

int osrm_osrvv(void) {
    Str src, bin, dst;
    const char *cc;
    int ok;

    if (osr_theme_only()) return osr_theme_only_skip("osrvv");

    str_initv(&src, &bin, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_dotfiles(), "/osrvv/osrvv.c", (const char *)NULL);
    ok = osrvv_dir(&bin);
    if (!ok) goto out;
    str_addzz(&dst, str_text(&bin), "/osrvv", (const char *)NULL);
#ifdef _WIN32
    str_addz(&dst, ".exe");
#endif

    /* No osrvv.c in this checkout: nothing to build, nothing to warn. */
    if (!file_exists(str_text(&src))) goto out;

    cc = find_cc();
    if (cc == NULL) {
        osr_warn("osrvv: no C compiler (cc/gcc/clang) - the prompt shows no "
                 "toolchain versions until osrvv is built");
        goto out;
    }

    ok = compile(cc, str_text(&bin), str_text(&src), str_text(&dst));

#ifdef _WIN32
    /* HKCU PATH plus this process, so the rest of this run finds it too. */
    if (ok) {
        osr_add_to_path(str_text(&bin));
        osr_successf("osrvv: %s", str_text(&dst));
    }
#endif

out:
    str_freev(&src, &bin, &dst, (Str *)NULL);
    return ok;
}
