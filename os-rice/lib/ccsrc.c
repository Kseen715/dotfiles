/* lib/ccsrc.c -- see lib/ccsrc.h.
 *
 * Six steps, in order: probe, dependencies, checkout, build, hello world,
 * symlink. Each mutating step is one `sh -c` under osr_run_step_user, as
 * modules/lcc.c runs its recipe: a configure line or a make with four
 * variables reads better as shell than as an argv vector.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "ccsrc.h"
#include "module.h"

#include <stddef.h>

/* say -- "<what> <name>" into out, for the step descriptions. */
static void say(Str *out, const char *what, const char *name) {
    str_setz(out, what, " ", name, (const char *)NULL);
}

/* quoted -- append "<text>" (double quotes included) to a script under
 * construction. Home directories with a double quote in them are not a case
 * this repo supports anywhere, so the text is not escaped further. */
static void quoted(Str *s, const char *text) {
    str_addc(s, '"');
    str_addzz(s, text, "\"", (const char *)NULL);
}

/* fetch_source -- a shallow clone of cc->repo into <prefix>/src, over a clean
 * prefix: a half-built tree from a failed run must not be reused. 1 on
 * success. */
static int fetch_source(const OsrCcSource *cc, const char *prefix) {
    Str script, desc;
    int ok;

    str_initv(&script, &desc, (Str *)NULL);
    str_addz(&script, "set -e; rm -rf ");
    quoted(&script, prefix);
    str_addz(&script, "; mkdir -p ");
    quoted(&script, prefix);
    str_addzz(&script, "/bin; git clone --depth 1 ", cc->repo, " ",
              (const char *)NULL);
    quoted(&script, prefix);
    str_addz(&script, "/src");
    say(&desc, "Fetching the source of", cc->name);
    ok = osr_run_sh_user(str_text(&desc), str_text(&script));
    str_freev(&script, &desc, (Str *)NULL);
    return ok;
}

/* build_recipe -- cc->script in the checkout, with PREFIX, SRC and MODROOT
 * exported. 1 on success. */
static int build_recipe(const OsrCcSource *cc, const char *prefix) {
    Str script, desc;
    int ok;

    str_initv(&script, &desc, (Str *)NULL);
    str_addz(&script, "set -e; PREFIX=");
    quoted(&script, prefix);
    /* `cd && pwd`: osr_mod_root is relative when osr was started from its own
     * directory, and the recipe runs somewhere else. */
    str_addz(&script, "; SRC=\"$PREFIX/src\"; MODROOT=$(cd ");
    quoted(&script, osr_mod_root());
    str_addzz(&script, " && pwd); export PREFIX SRC MODROOT; cd \"$SRC\"; ",
              cc->script, (const char *)NULL);
    say(&desc, "Building", cc->name);
    ok = osr_run_sh_user(str_text(&desc), str_text(&script));
    str_freev(&script, &desc, (Str *)NULL);
    return ok;
}

/* verify_hello -- compile AND run a hello world with exe, its own bin/ on
 * PATH: a driver that spawns its preprocessor by bare name (SmallerC's smlrcc
 * spawns smlrpp) finds it no other way. 1 when it ran. */
static int verify_hello(const OsrCcSource *cc, const char *prefix,
                        const char *exe) {
    Str script, desc;
    int ok;

    str_initv(&script, &desc, (Str *)NULL);
    str_setz(&script, prefix, "/src/hello.c", (const char *)NULL);
    osr_write_user(
        str_text(&script),
        "#include <stdio.h>\nint main(void){printf(\"ok\\n\");return 0;}\n");
    str_reset(&script);
    str_addz(&script, "set -e; PATH=");
    quoted(&script, prefix);
    str_addz(&script, "/bin:$PATH; export PATH; cd ");
    quoted(&script, prefix);
    str_addz(&script, "/src; ");
    quoted(&script, exe);
    str_addz(&script, " -o hello.out hello.c; ./hello.out");
    say(&desc, "Verifying a hello world with", cc->name);
    ok = osr_run_sh_user(str_text(&desc), str_text(&script));
    if (!ok) osr_warnf("%s built but its hello world did not run", cc->name);
    str_freev(&script, &desc, (Str *)NULL);
    return ok;
}

/* link_onto_path -- every program under <prefix>/bin symlinked into
 * ~/.local/bin, which the 00-env.zsh layer puts on PATH. Not only the driver:
 * cproc ships cproc-qbe beside it, and SmallerC's driver looks up its
 * smlrpp/smlrc/smlrl on PATH. 1 on success. */
static int link_onto_path(const OsrCcSource *cc, const char *prefix) {
    Str script, desc;
    int ok;

    str_initv(&script, &desc, (Str *)NULL);
    str_addz(&script, "set -e; P=");
    quoted(&script, prefix);
    str_addz(&script, "; B=");
    quoted(&script, osr_mod_home());
    str_addz(&script,
             "/.local/bin; mkdir -p \"$B\"; ln -sf \"$P\"/bin/* \"$B\"/");
    say(&desc, "Linking onto PATH:", cc->name);
    ok = osr_run_sh_user(str_text(&desc), str_text(&script));
    str_freev(&script, &desc, (Str *)NULL);
    return ok;
}

int osr_cc_from_source(const OsrCcSource *cc) {
    Str prefix, exe, desc;
    int ok = 1;

    str_initv(&prefix, &exe, &desc, (Str *)NULL);
    str_addzz(&prefix, osr_mod_home(), "/.local/share/", cc->name,
              (const char *)NULL);
    str_addzz(&exe, str_text(&prefix), "/bin/", cc->name, (const char *)NULL);

    if (file_is_exec(str_text(&exe))) {
        osr_infof("%s already installed at %s - skipping", cc->name,
                  str_text(&prefix));
        goto out;
    }

    say(&desc, "Installing build dependencies for", cc->name);
    ok = osr_pkg_install_step(str_text(&desc), cc->pkgs)
         && fetch_source(cc, str_text(&prefix))
         && build_recipe(cc, str_text(&prefix));
    if (ok && !file_is_exec(str_text(&exe))) {
        osr_warnf("%s built but left no driver at %s", cc->name,
                  str_text(&exe));
        ok = 0;
    }
    /* A cross compiler is taken at its word: its output cannot run here. */
    if (ok && cc->hosted)
        ok = verify_hello(cc, str_text(&prefix), str_text(&exe));
    ok = ok && link_onto_path(cc, str_text(&prefix));
    if (ok) osr_successf("%s installed at %s", cc->name, str_text(&prefix));

out:
    str_freev(&prefix, &exe, &desc, (Str *)NULL);
    return ok;
}
