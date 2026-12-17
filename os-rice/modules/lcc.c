/* modules/lcc.c -- lcc, the retargetable ANSI C compiler (drh/lcc, 1995-2002).
 *
 * No distro packages lcc (it has been abandoned since 2002), so this module
 * is the only route to it: it fetches the upstream tarball, builds it with
 * the box's own compiler, installs the whole tree under ~/.local/share/lcc,
 * and symlinks `lcc` onto PATH -- the driver bakes its prefix in at install
 * time, so a bare `lcc` in a terminal just works.
 *
 * WHY THE PATCHES -- lcc is an ANSI C89 compiler on a 2026 glibc host, and
 * every quirk here exists because of that. The patched driver and the one
 * header rcc cannot parse are shipped next to this file (modules/src/
 * lcc-linux.c, modules/src/lcc-struct_mutex.h) so the diff is reviewable.
 * Verified against glibc 2.4x / gcc 15:
 *
 *   - lcc's only x86 backend is 32-bit i386 (elf_i386, /lib/ld-linux.so.2),
 *     so the build needs gcc -m32 and 32-bit dev libraries. That is the
 *     `multilib` logical package, installed only when a real -m32 probe
 *     fails, and the driver links the 32-bit crt files from /usr/lib32.
 *   - gcc 15 hard-errors on implicit-int, so the 2002 sources compile with
 *     CC='cc -std=gnu89'; the runtime library (liblcc.a) is built with
 *     CC='cc -m32 -std=gnu89' because the linker that consumes it is 32-bit.
 *   - cpp-15 defaults to gnu17, which defines __STDC_VERSION__ -- a build
 *     tool like nob.c then picks its C99 header instead of its C89 one. The
 *     driver's cpp line is forced to -std=c89.
 *   - -U__GNUC__ cannot undefine a builtin macro in cpp-15, so glibc still
 *     emits __attribute__/restrict/inline gcc-isms that rcc's C89 parser
 *     rejects; the driver neutralizes them with -D stubs.
 *   - modern GNU as defaults to 64-bit; the driver passes -32.
 *
 * Idempotent (SS2): when ~/.local/share/lcc/lcc already exists the whole
 * build is skipped. Not themable. C89.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "../lib/archive.h"
#include "../lib/module.h"
#include "../lib/fetch.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LCC_URL "https://github.com/drh/lcc/archive/refs/heads/master.tar.gz"
#define LCC_REL ".local/share/lcc"

/* join -- a/b into out (out is reset). */
static void join(Str *out, const char *a, const char *b) {
    str_reset(out);
    str_addz(out, a);
    if (out->len > 0 && out->p[out->len - 1] != '/') str_addc(out, '/');
    str_addz(out, b);
}

/* is_exec -- 1 when path exists and is executable by its owner. */
static int is_exec(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & S_IXUSR) != 0;
}

/* trim_nl -- drop the single trailing newline osr_run_capture leaves. */
static void trim_nl(Str *s) {
    if (s->len > 0 && s->p[s->len - 1] == '\n') {
        s->p[s->len - 1] = '\0';
        s->len--;
    }
}

/* gcc_print -- `gcc [-m32] -print-file-name=<what>`, returning 1 when gcc
 * names a real path for it. A bare name (no '/') is gcc's way of saying it
 * has no such file, which is exactly how a missing 32-bit multilib reports
 * itself. */
static int gcc_print(Str *out, int want_m32, const char *what) {
    char *argv[4];
    int n = 0;
    argv[n++] = (char *)"gcc";
    if (want_m32) argv[n++] = (char *)"-m32";
    argv[n++] = (char *)what;
    argv[n] = NULL;
    str_reset(out);
    if (!osr_run_capture(argv, out)) return 0;
    trim_nl(out);
    return out->len > 0 && strchr(out->p, '/') != NULL;
}

/* sed_escape -- copy s into out (reset first), backslash-escaping the three
 * characters sed reads specially in a replacement text: &, \ and the #
 * delimiter this module's sed commands use. */
static void sed_escape(Str *out, const char *s) {
    const char *p;
    str_reset(out);
    for (p = s; *p != '\0'; p++) {
        if (*p == '&' || *p == '\\' || *p == '#') str_addc(out, '\\');
        str_addc(out, *p);
    }
}

/* run_sh_user -- one osr_run_step_user around `sh -c <script>`. */
static int run_sh_user(const char *desc, const char *script) {
    char *argv[4];
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)script;
    argv[3] = NULL;
    return osr_run_step_user(desc, argv);
}

/* ensure_toolchain -- a C toolchain (`build` maps to build-essential /
 * base-devel / gcc+make per distro) and 32-bit dev libraries, the latter gated
 * on a REAL probe: only a box whose `gcc -m32` cannot name crtbegin.o needs the
 * `multilib` package. */
static int ensure_toolchain(void) {
    static const char *const pkgs[] = { "build", NULL };
    static const char *const ml[] = { "multilib", NULL };
    Str crtbegin;
    int ok = 1;

    if (!osr_pkg_install_step("Installing lcc build toolchain", pkgs)) return 0;
    str_init(&crtbegin);
    if (!gcc_print(&crtbegin, 1, "-print-file-name=crtbegin.o")) {
        osr_pkg_install_step_try("Installing 32-bit dev libraries", ml);
        if (!gcc_print(&crtbegin, 1, "-print-file-name=crtbegin.o")) {
            osr_warnf("lcc needs 32-bit multilib dev libraries (gcc -m32) and "
                      "none could be installed - skipping lcc");
            ok = 0;
        }
    }
    str_free(&crtbegin);
    return ok;
}

/* have_downloader -- something to fetch the source tarball with. */
static int have_downloader(void) {
    osr_fetch_ensure();
    if (osr_fetch_backend()[0] != '\0') return 1;
    osr_warnf("lcc: no downloader available (curl/wget) - skipping");
    return 0;
}

/* prepare_tree -- a clean slate, then the directory skeleton: a failed run
 * must not leave half-built objects behind for the rerun to reuse. */
static int prepare_tree(const char *prefix, const char *src) {
    Str script;
    int ok;

    str_init(&script);
    str_setz(&script, "rm -rf ", prefix, " && mkdir -p ", src, " ", prefix,
             "/include ", prefix, "/gcc ", prefix, "/include-patch/bits",
             (const char *)NULL);
    ok = run_sh_user("Preparing lcc install directory", str_text(&script));
    str_free(&script);
    return ok;
}

/* fetch_source -- the upstream tarball, unpacked as <src>/lcc. */
static int fetch_source(const char *src) {
    Str gz, script;
    OsrExtract ex;
    int ok;

    str_initv(&gz, &script, (Str *)NULL);
    join(&gz, src, "lcc.tar.gz");
    ok = osr_fetch_download(LCC_URL, str_text(&gz), 0);
    if (!ok) osr_warnf("lcc: failed to download the source tarball");
    if (ok) {
        osr_extract_init(&ex);
        ex.archive = str_text(&gz);
        ex.dest_dir = src;
        ok = osr_extract(&ex);
        if (!ok) osr_warnf("lcc: failed to extract the source tarball");
    }
    /* The tarball unpacks as lcc-master/; the build expects lcc/. */
    if (ok) {
        str_setz(&script, "mv ", src, "/lcc-master ", src, "/lcc",
                 (const char *)NULL);
        ok = run_sh_user("Extracting lcc source", str_text(&script));
    }
    str_freev(&gz, &script, (Str *)NULL);
    return ok;
}

/* patch_driver -- the patched driver, with the prefix baked into
 * @LCCPREFIX@. */
static int patch_driver(const char *prefix, const char *srclcc) {
    Str patch, esc, script;
    int ok;

    str_initv(&patch, &esc, &script, (Str *)NULL);
    join(&patch, osr_mod_root(), "modules/src/lcc-linux.c");
    sed_escape(&esc, prefix);
    str_setz(&script, "cp ", str_text(&patch), " ", srclcc,
             "/etc/linux.c && sed -i 's#@LCCPREFIX@#", str_text(&esc), "/#g' ",
             srclcc, "/etc/linux.c", (const char *)NULL);
    ok = run_sh_user("Patching lcc driver for this host", str_text(&script));
    str_freev(&patch, &esc, &script, (Str *)NULL);
    return ok;
}

/* ship -- copy modules/src/<name> to <prefix><rel>. */
static int ship(const char *desc, const char *name, const char *prefix,
                const char *rel) {
    Str patch, script;
    int ok;

    str_initv(&patch, &script, (Str *)NULL);
    join(&patch, osr_mod_root(), "modules/src/");
    str_addz(&patch, name);
    str_setz(&script, "cp ", str_text(&patch), " ", prefix, rel,
             (const char *)NULL);
    ok = run_sh_user(desc, str_text(&script));
    str_freev(&patch, &script, (Str *)NULL);
    return ok;
}

/* install_overlays -- the patched driver and the glibc headers rcc cannot
 * parse. struct_mutex.h and byteswap.h (whose `0x...ull` constants rcc has no
 * C99 lexer for) land in include-patch/bits/, where they shadow /usr/include.
 * stddef.h (whose size_t clashes with glob.h's own under _XOPEN_SOURCE) lands
 * in include/ -- the FIRST -I on the driver's path -- so it shadows gcc's
 * stddef.h entirely and the identical typedef never reaches rcc twice. */
static int install_overlays(const char *prefix, const char *srclcc) {
    return patch_driver(prefix, srclcc)
           && ship("Installing patched glibc header", "lcc-struct_mutex.h",
                   prefix, "/include-patch/bits/struct_mutex.h")
           && ship("Installing patched glibc byteswap.h", "lcc-byteswap.h",
                   prefix, "/include-patch/bits/byteswap.h")
           && ship("Installing lcc stddef.h overlay", "lcc-stddef.h", prefix,
                   "/include/stddef.h");
}

/* install_support -- lcc's own headers plus the gcc support dir the driver
 * links against. The four gcc paths come from `gcc -print-file-name`, so this
 * follows whatever gcc version and multilib layout the box actually has. */
static int install_support(const char *prefix, const char *srclcc) {
    Str crtbegin, crtend, libgcc, incdir, script;
    int ok;

    str_initv(&crtbegin, &crtend, &libgcc, &incdir, &script, (Str *)NULL);
    gcc_print(&crtbegin, 1, "-print-file-name=crtbegin.o");
    gcc_print(&crtend, 1, "-print-file-name=crtend.o");
    gcc_print(&libgcc, 1, "-print-file-name=libgcc.a");
    gcc_print(&incdir, 0, "-print-file-name=include");
    str_setz(&script, "cp ", srclcc, (const char *)NULL);
    str_addz(&script, "/include/x86/linux/* ");
    str_addzz(&script, prefix, "/include/ && ln -sf /usr/bin/cpp ", prefix,
              "/gcc/cpp && ln -sf \"", str_text(&incdir), "\" ", prefix,
              "/gcc/include && ln -sf \"", str_text(&crtbegin), "\" ", prefix,
              "/gcc/crtbegin.o && ln -sf \"", str_text(&crtend), "\" ", prefix,
              "/gcc/crtend.o && ln -sf \"", str_text(&libgcc), "\" ", prefix,
              "/gcc/libgcc.a", (const char *)NULL);
    ok = run_sh_user("Installing lcc headers and gcc support dir",
                     str_text(&script));
    str_freev(&crtbegin, &crtend, &libgcc, &incdir, &script, (Str *)NULL);
    return ok;
}

/* build -- the runtime library first and 32-bit (the driver links 32-bit
 * binaries against it); the driver, compiler proper, preprocessor and profile
 * tools are host-64-bit and compile with -std=gnu89 because gcc 15 treats the
 * 2002 code's implicit-int as an error. */
static int build(const char *prefix, const char *srclcc) {
    Str patch, script;
    int ok;

    str_initv(&patch, &script, (Str *)NULL);
    str_setz(&script, "cd ", srclcc, " && make BUILDDIR=", prefix,
             " CC=\"cc -m32 -std=gnu89\" CFLAGS=\"-g\" liblcc",
             (const char *)NULL);
    ok =
        run_sh_user("Building lcc runtime library (32-bit)", str_text(&script));
    /* rcc's C front end must tolerate an *identical* typedef redeclaration:
     * with _XOPEN_SOURCE set, glibc's glob.h and <stddef.h> both typedef
     * size_t, and where gcc accepts the C11-style identical redeclaration the
     * 2002 C89 rcc hard-errors (the os-rice tree triggers it). The patch
     * script is idempotent. */
    if (ok) {
        join(&patch, osr_mod_root(), "modules/src/lcc-patch-decl.sh");
        str_setz(&script, "sh ", str_text(&patch), " ", srclcc, "/src/decl.c",
                 (const char *)NULL);
        ok =
            run_sh_user("Patching rcc to accept identical typedef redefinition",
                        str_text(&script));
    }
    if (ok) {
        str_setz(&script, "cd ", srclcc, " && make BUILDDIR=", prefix,
                 (const char *)NULL);
        str_addz(&script,
                 " HOSTFILE=etc/linux.c CC=\"cc -std=gnu89\" CFLAGS=\"-g\" "
                 "rcc lburg cpp lcc bprint");
        ok = run_sh_user("Building lcc compiler", str_text(&script));
    }
    str_freev(&patch, &script, (Str *)NULL);
    return ok;
}

/* verify -- the driver must compile AND run a hello in one shot. */
static int verify(const char *prefix, const char *src) {
    Str script;
    int ok;

    str_init(&script);
    str_setz(&script, src, "/hello.c", (const char *)NULL);
    osr_write_user(
        str_text(&script),
        "#include <stdio.h>\nint main(void){printf(\"lcc ok\\n\");return 0;}\n");
    str_setz(&script, "cd ", src, " && ", prefix,
             "/lcc -o hello hello.c && ./hello", (const char *)NULL);
    ok = run_sh_user("Verifying lcc on a hello world", str_text(&script));
    if (!ok)
        osr_warnf(
            "lcc built but its hello world did not run - something is off");
    str_free(&script);
    return ok;
}

/* link_onto_path -- ~/.local/bin is on the profile's PATH (the 00-env.zsh
 * layer), so a bare `lcc` in any terminal resolves to the installed driver. */
static int link_onto_path(const char *prefix) {
    Str bin, script;
    int ok;

    str_initv(&bin, &script, (Str *)NULL);
    join(&bin, osr_mod_home(), ".local/bin");
    str_setz(&script, "mkdir -p ", str_text(&bin), " && ln -sf ", prefix,
             "/lcc ", str_text(&bin), "/lcc", (const char *)NULL);
    ok = run_sh_user("Linking lcc onto PATH", str_text(&script));
    str_freev(&bin, &script, (Str *)NULL);
    return ok;
}

int osrm_lcc(void) {
    Str prefix, src, srclcc, driver;
    const char *p, *s, *l;
    int ok = 1;

    str_initv(&prefix, &src, &srclcc, &driver, (Str *)NULL);
    join(&prefix, osr_mod_home(), LCC_REL);
    join(&src, str_text(&prefix), "src");
    join(&srclcc, str_text(&src), "lcc");
    p = str_text(&prefix);
    s = str_text(&src);
    l = str_text(&srclcc);

    /* Idempotency probe (SS2): the driver already in place means the whole
     * build is skipped -- no network, no compiler, no rerun cost. */
    join(&driver, p, "lcc");
    if (is_exec(str_text(&driver))) {
        osr_infof("lcc already installed at %s - skipping", p);
    } else {
        ok = ensure_toolchain() && have_downloader() && prepare_tree(p, s)
             && fetch_source(s) && install_overlays(p, l)
             && install_support(p, l) && build(p, l) && verify(p, s)
             && link_onto_path(p);
        if (ok)
            osr_successf(
                "lcc installed at %s - type `lcc` to compile (32-bit i386)", p);
    }

    str_freev(&prefix, &src, &srclcc, &driver, (Str *)NULL);
    return ok;
}
