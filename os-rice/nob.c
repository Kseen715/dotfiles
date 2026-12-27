/* nob.c -- build script for the os-rice Windows C core. Replaces the old
 * Makefile: this only needs a C compiler, never a separate `make` binary
 * (the actual complaint that started this file: `make` on Windows meant
 * one more thing to install/PATH-manage besides gcc -- see
 * PLAN_UNIVERSAL.md decision 6). Bootstrap once, then just run it:
 *
 *   mkdir build
 *   cc -o build/nob nob.c   (build\nob.exe on Windows)
 *   ./build/nob             (builds the full static programs)
 *   ./build/nob static      (same as the default)
 *   ./build/nob runtime     (builds build/osr-runtime, modules on demand)
 *   ./build/nob both        (builds static and runtime outputs)
 *   ./build/nob test        (builds both + runs the test suite)
 *   ./build/nob clean
 *   CC=i686-w64-mingw32-gcc ./build/nob   (cross-build build/osr.exe for the
 *                            Windows XP tier from Linux; see target_windows)
 *   ./build/nob -v          (any of the above, with full command lines)
 *   ./build/nob -t          (any of the above, timed: how long each unit
 *                            took to compile and each binary to link)
 *   ./build/nob -j N test   (N test binaries at once; the default is one per
 *                            hardware thread, and NOB_JOBS says the same
 *                            thing for the `make` wrapper. -t implies -j 1,
 *                            because a timing is only meaningful when one
 *                            command runs at a time)
 *
 * Commands are echoed the way an autoconf build with silent rules prints
 * them -- "TCC      build/obj/lib_net.o", "LD       build/install" -- so a
 * full build reads as one line per output instead of one wrapped
 * paragraph, and the tag names the compiler that actually ran (GCC, TCC,
 * ZIG CC, ...); -v/--verbose (or NOB_VERBOSE=1, for the `make` wrapper,
 * which forwards no arguments) prints the full command lines instead. See
 * "autoconf-style command echo" near main(). A finished step's line carries
 * the time it took; see "live step times" below.
 *
 * Every binary this script produces -- nob itself included -- lands under
 * build/, never next to the sources: build/install, build/wallpaper, the
 * test binaries in build/test/, the objects in build/obj/. So the source
 * tree stays clean, one .gitignore line (build/) covers the lot, and
 * `clean` has a single place to look.
 *
 * The compiler is chosen for you: with $CC unset, the fastest of a short
 * preferred list that actually works on this host wins (tcc, then "zig cc",
 * then gcc, then cc -- see "picking the compiler" below), and the answer is
 * cached in build/cc.detected. Set $CC to override it outright (CC=clang
 * ./nob); `./build/nob clean` re-runs the detection. Both flag dialects are
 * handled: a compiler named cl/clang-cl gets MSVC's spelling (/W4, /c, /Fo,
 * *.lib), everything else gets gcc/clang's. Switching compilers forces a
 * full rebuild, because objects are not portable between them.
 *
 * Builds are incremental: a source is recompiled only when its object is
 * older than the source, and a binary is relinked only when it is older
 * than the objects it is made of, so a second run in a row does nothing
 * (see needs_compile/needs_link below). `./build/nob clean` forces the
 * next build to be a full one.
 *
 * After the first bootstrap you never type that gcc line again -- nob.h's
 * "Go Rebuild Urself" technology (NOB_GO_REBUILD_URSELF below) recompiles
 * nob on the spot whenever nob.c itself changes, before doing anything
 * else. osr.ps1/osr.bat lean on exactly this: they just run
 * `build\nob.exe`, even the very first time it doesn't exist yet (see
 * osr.ps1, which creates build/ and bootstraps into it).
 *
 * nob.c/nob.h are build-time tooling, run only on the developer/CI host --
 * unlike install.c and the lib sources they are never cross-compiled for the XP
 * target, so unlike those files this one is free to use C99 (nob.h itself
 * requires it).
 */
/* Pick the backend from the language mode the compiler is actually in:
 * __STDC_VERSION__ is defined only from C99 on (199901L, 201112L, ...); in
 * C89 -- and on compilers like MSVC that never define it -- it is absent,
 * which is exactly when nob.h (a C99 header) cannot be used. NOB89 forces
 * the fallback regardless. */
#if defined(NOB89) || !defined(__STDC_VERSION__) || (__STDC_VERSION__ < 199901L)
#define NOB89_IMPLEMENTATION
#include "nob89.h"
#else
#define NOB_IMPLEMENTATION
#include "nob.h"
#endif

#include <ctype.h>
#include <stdarg.h>
#include <string.h>
#ifdef _WIN32
#undef _WINCON_ /* nob.h defines it to keep the console API out */
#ifndef LF_FACESIZE
#define LF_FACESIZE 32 /* wincon.h needs it, and nob.h sets NOGDI */
#endif
#include <wincon.h>
#else
#include <sys/time.h>  /* gettimeofday, for `nob -t`; see now_secs() */
#include <sys/ioctl.h> /* TIOCGWINSZ, for the test readout; see term_cols() */
#endif

/* HOST_EXE -- the executable suffix of the machine nob itself runs on. It
 * names only nob's own scratch files (the compiler probe); what the build
 * PRODUCES is named by exe() below, which follows the TARGET instead -- the
 * two differ whenever this is a cross build (Linux host, XP target). */
#ifdef _WIN32
#define HOST_EXE ".exe"
#else
#define HOST_EXE ""
#endif

/* Everything this script writes goes under BUILD_DIR: programs directly in
 * it, test binaries in its test/ subdirectory, objects in obj/. Nothing is
 * ever written next to a source file, so the tree a developer reads stays
 * free of build output and `clean` (plus .gitignore) has one place to look.
 * install.c/wallpaper.c know about this layout too -- being one level down
 * from the os-rice root is exactly why they resolve rices/themes/modules
 * from their exe's *parent* directory (see install.c's main). */
#define BUILD_DIR    "build"
#define OBJ_DIR      BUILD_DIR "/obj"
#define TEST_BIN_DIR BUILD_DIR "/test"

/* The vendored TLS stack and the trust store it needs, both of which exist
 * for one tier: Windows XP's schannel has no TLS 1.2 and never will, so that
 * build carries its own (thirdparty/VENDOR.md says why, lib/tls.c uses it).
 * CACERT_SRC is generated -- gen_cacert() turns the PEM into an array -- so
 * it lives under build/ with the other outputs. */
#define CACERT_PEM "thirdparty/cacert.pem"
#define CACERT_SRC BUILD_DIR "/cacert_pem.c"

/* mkdir_if_needed -- nob_mkdir_if_not_exists() logs "directory `x` already
 * exists" on every single run; now that an up-to-date build prints nothing
 * else, those two lines would be the whole output. Only call it when there
 * is actually a directory to create, so the "created directory" line still
 * shows up the one time it matters. */
static bool mkdir_if_needed(const char *path) {
    if (nob_file_exists(path) > 0) return true;
    return nob_mkdir_if_not_exists(path);
}

/* --- per-command timing (`nob -t`) -----------------------------------
 *
 * `nob -t` / `--time` (or NOB_TIME=1, for the `make` wrapper, which forwards
 * no arguments) appends the wall-clock cost of each compile and link to the
 * line that already names it:
 *
 *   TCC      build/obj/lib_yaml.o                    0.412s
 *   LD       build/osr                               0.088s
 *   total                                            3.907s
 *   size     build/osr                                1.2M
 *
 * The numbers are only meaningful if one command runs at a time, so timing
 * also serialises the build: an async batch shares the machine, and each
 * member's wall clock would then measure the contention rather than the
 * file. That makes a timed build slower than a real one -- it is a profile
 * of the tree, not a stopwatch on the build you would actually run, and the
 * total printed at the end is the serial total, not what `nob` costs you.
 *
 * Only commands nob decided to issue are timed; an up-to-date tree runs
 * nothing and reports nothing, so `nob clean && nob -t` is the way to time
 * every unit.
 */
static bool timing = false;
static double timed_total = 0.0;

/* timed_bin -- the last program run_timed() linked, so the total block can
 * end with how big the thing we just built actually is. Objects are skipped:
 * the interesting number is the executable, not its parts. */
static char timed_bin[512];

/* now_secs -- a monotonic-ish clock in seconds. Not clock(), which counts
 * this process's CPU time and would report ~0 for a compiler that runs in a
 * child; not time(), whose one-second resolution is coarser than most of the
 * units here. nob.h has nob_nanos_since_unspecified_epoch(), but nob89.h
 * (the C89 backend) does not, and this file has to build against both. */
#ifdef _WIN32
static double now_secs(void) { return (double)GetTickCount() / 1000.0; }
#else
static double now_secs(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}
#endif

/* pending_echo -- the brief line for the command now running, parked by the
 * log handler instead of printed, so the duration can be appended to it and
 * one line still describes one command. Empty when the handler did not
 * produce one (that is `nob -v`, which prints full command lines itself). */
static char pending_echo[512];

/* park_echo -- true while start_step() starts a command: the handler parks
 * the brief line in pending_echo instead of printing it. */
static bool park_echo = false;

/* report_timed_total -- the last line of a timed run, whichever subcommand
 * ran; registered with atexit() because main() returns from a dozen places
 * and the total is worth printing after every one of them. Silent when
 * nothing was rebuilt, so an up-to-date tree still prints nothing. */
/* file_size -- bytes in `path`, or -1. fopen/fseek/ftell rather than stat():
 * one spelling that compiles on both hosts and in C89, for a number printed
 * once per run. */
static long file_size(const char *path) {
    long n;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    n = ftell(f);
    fclose(f);
    return n;
}

/* human_size -- 1.2M / 340K / 512B, du -h style: one significant fraction is
 * all anyone reads off a size line. sprintf, not snprintf, which nob.c's C89
 * backend cannot count on; the longest output here is a dozen characters and
 * every caller passes at least 32. */
static void human_size(char *buf, long bytes) {
    static const char units[] = "BKMG";
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && units[u + 1] != '\0') {
        v /= 1024.0;
        u++;
    }
    if (u == 0)
        sprintf(buf, "%ldB", bytes);
    else
        sprintf(buf, "%.1f%c", v, units[u]);
}

static void report_timed_total(void) {
    long bytes;
    if (timed_total <= 0.0) return;
    fprintf(stderr, "  %-8s %-37s %8.3fs\n", "total", "", timed_total);
    if (timed_bin[0] == '\0') return;
    bytes = file_size(timed_bin);
    if (bytes >= 0) {
        char size[32];
        human_size(size, bytes);
        fprintf(stderr, "  %-8s %-37s %8s\n", "size", timed_bin, size);
    }
}

/* run_timed -- run one command, print what it cost. Synchronous by
 * construction; see the note above on why. */
static bool run_timed(Nob_Cmd *cmd, const char *what) {
    double start;
    bool ok;
    pending_echo[0] = '\0';
    start = now_secs();
    ok = nob_cmd_run(cmd);
    {
        double secs = now_secs() - start;
        size_t len = what != NULL ? strlen(what) : 0;
        timed_total += secs;
        /* remember the program, not the object it was made of */
        if (ok && len >= 2 && len < sizeof(timed_bin)
            && strcmp(what + len - 2, ".o") != 0
            && (len < 4 || strcmp(what + len - 4, ".obj") != 0)) {
            strcpy(timed_bin, what);
        }
        if (pending_echo[0] != '\0') {
            fprintf(stderr, "%-48s %8.3fs\n", pending_echo, secs);
        } else {
            fprintf(stderr, "  %-8s %-38s %8.3fs\n", "TIME", what, secs);
        }
    }
    return ok;
}

/* cmd_append_args -- append a NULL-terminated list of arguments. C89 has no
 * variadic macros, so this plain variadic *function* stands in for nob.h's
 * variadic nob_cmd_append() wherever several arguments are pushed at once;
 * nob.c then works unchanged against both nob.h and the C89 nob89.h. */
static void cmd_append_args(Nob_Cmd *cmd, ...) {
    va_list ap;
    const char *arg;
    va_start(ap, cmd);
    for (;;) {
        arg = va_arg(ap, const char *);
        if (arg == NULL) break;
        nob_cmd_append(cmd, arg);
    }
    va_end(ap);
}

/* --- what gets compiled, and where it goes -------------------------------
 *
 * Three lists, and which one a unit is in says what kind of unit it is.
 *
 * core_srcs      compiled on every host. Either the unit is plain C89 (the
 *                string kit, the manifest and map parsers, the renderers), or
 *                it holds both systems' bodies under one #ifdef -- which is
 *                what makes it ONE unit rather than two files with the same
 *                job. lib/pkg.c, lib/module.c, lib/ui.c and lib/detect.c are
 *                all of the second kind.
 * posix_srcs     the subsystems that exist only on POSIX: a GNOME session,
 *                MSRs and sysfs hwmon, the fork-based fetch layer, the suite
 *                runner.
 * win_srcs       the subsystems that exist only on Windows.
 * tls_srcs       the vendored TLS stack, prepended to either of those when the
 *                target carries its own TLS (target_needs_own_tls).
 *
 * The modules are in none of them: every modules/<name>.c is one, and says
 * itself which systems it is for (see load_modules).
 *
 * There used to be two lists linking two different programs -- install.exe
 * from lib_srcs, build/osr from posix_srcs -- with their own module tables and
 * their own log lines. One program now, one command table, one registry.
 */
static const char *core_srcs[] = {
    "lib/common.c",
    "lib/log.c",
    "lib/ui.c",
    "lib/state.c",
    "lib/user.c",
    "lib/detect.c",
    "lib/theme.c",
    "lib/render.c",
    "lib/install.c",
    "lib/module.c",
    "lib/modules.c",
    "lib/pkg.c",
    "lib/build.c",
    "lib/build_apps.c",
    "lib/config.c",
    "lib/apply.c",
    "lib/preflight.c",
    "lib/needs.c",
    "lib/modcheck.c",
    "lib/reload.c",
    "lib/migrate.c",
    "lib/git.c",
    "lib/service.c",
    "lib/fonts.c",
    "lib/wallpaper.c",
    "lib/elevate.c",
    /* lib/fetch.c holds both transports and the two URL parsers above them;
     * it was lib/net.c and lib/fetch.c, one per system, publishing different
     * names for the same three acts. */
    "lib/fetch.c",
    /* lib/tls.c is fetch.c's transport of last resort: the Windows XP tier's
     * own TLS is too old to reach any host worth fetching from, and a POSIX box
     * may have no downloader at all, so those builds bring BearSSL along (see
     * tls_srcs / target_needs_own_tls). Core because the URL parsers at the top
     * of it are portable and the suite asserts them wherever it runs --
     * everything below them is under #ifdef OSR_HAVE_BEARSSL. */
    "lib/tls.c",
    /* The vendored YAML parser's implementation (thirdparty/yaml.h). Core
     * rather than static-only: config parsing is what it is here for, and
     * that lives in the runtime host too. */
    "lib/yaml.c",
    /* The vendored decoders (thirdparty/lzmasdk.h, miniz.h, bzip2.h, zstd.h,
     * rar.h), one implementation unit each in the style of lib/yaml.c and
     * lib/bearssl.c. Unconditional: an archive is opened on every tier, and
     * the tiers where the system has no extractor at all -- Windows XP, a
     * minimal POSIX box -- are the ones that cannot ask for a build flag.
     * lib/rar_shim.c is ours: the read stack libarchive's RAR readers expect
     * under them, so it is warned about like the rest of the tree. */
    "lib/lzmasdk.c",
    "lib/miniz.c",
    "lib/bzip2.c",
    "lib/zstd.c",
    "lib/rar.c",
    "lib/rar_shim.c",
    /* lib/archive.c is the chokepoint over all of it: sniff, prefer the
     * system tool when the box has one, otherwise drive the vendored
     * decoders. Core for the same reason lib/tls.c is -- the sniffer, the tar
     * and ar readers and the write path are plain C and compile everywhere,
     * and only the parts that need a decoder sit under OSR_HAVE_ARCHIVE. */
    "lib/archive.c",
};
#define CORE_SRCS_COUNT (sizeof(core_srcs) / sizeof(core_srcs[0]))

static const char *posix_srcs[] = {
    /* The source: builders, one group per unit; lib/build.c searches their
     * tables. */
    "lib/buildkit.c",
    "lib/build_release.c",
    "lib/build_vendor.c",
    "lib/build_opt.c",
    "lib/build_source.c",
    "lib/ccsrc.c",
    "lib/update.c",
    "lib/gnome.c",
    "lib/testrun.c",
    "lib/benchmark.c",
    /* lib/bench/ -- CPU measurement. Unconditional within this list: every
     * architecture has a throughput number worth taking, and the power layer
     * degrades to "no sensor" rather than to a wrong reading. */
    "lib/bench/cpu.c",
    "lib/bench/power.c",
    "lib/bench/util.c",
    "lib/undervolt.c",
    /* lib/uv/ -- the undervolting backends. backend.c and generic_opp.c are
     * unconditional: the probe has to work everywhere, including on an arch
     * with no voltage control at all, because "what does this machine expose"
     * is the first question and the one most likely to be answered "nothing".
     * The vendor mailboxes are added under arch guards as they land. */
    "lib/uv/backend.c",
    "lib/uv/generic_opp.c",
    "lib/uv/journal.c",
};
#define POSIX_SRCS_COUNT (sizeof(posix_srcs) / sizeof(posix_srcs[0]))

/* tls_srcs -- the vendored TLS stack and its trust store, built only where
 * the target needs its own TLS (target_needs_own_tls). Its own list rather
 * than part of either system's: nothing in it is Windows-specific, and
 * target_srcs() prepends it to whichever list the target uses. */
static const char *tls_srcs[] = {
    /* The CA bundle as an array, generated from thirdparty/cacert.pem by
     * gen_cacert() below. lib/tls.c decodes it into trust anchors: XP's own
     * root store expired years ago, so trust travels with the binary. */
    CACERT_SRC,
    /* The vendored TLS stack's implementation (thirdparty/bearssl.h): 63k
     * lines of upstream, the single most expensive unit in the tree. */
    "lib/bearssl.c",
};
#define TLS_SRCS_COUNT (sizeof(tls_srcs) / sizeof(tls_srcs[0]))

static const char *win_srcs[] = {
    "lib/build_win.c",
    "lib/wintweak.c",
};
#define WIN_SRCS_COUNT (sizeof(win_srcs) / sizeof(win_srcs[0]))

/* MODULES_GEN -- the modules' OSR_MODULE and OSR_NEED rows, copied out of
 * modules/ by load_modules(); lib/modules.c and lib/needs.c include it. */
#define MODULES_GEN BUILD_DIR "/modules.gen.h"
#define MAX_MODULES 1024

/* MAX_HOST_SRCS -- the bound for a stack array holding what target_srcs()
 * hands back. The pick is a runtime one (see target_windows), so the array
 * has to fit either list, plus the TLS units and the modules either may
 * carry. */
#define MAX_HOST_SRCS                                                        \
    ((POSIX_SRCS_COUNT > WIN_SRCS_COUNT ? POSIX_SRCS_COUNT : WIN_SRCS_COUNT) \
     + TLS_SRCS_COUNT + MAX_MODULES)

/* The runtime host (D-4a) compiles every unit except the modules, plus this
 * one, which loads a module's object on demand instead. */
#define POSIX_RUNTIME_SRC "lib/module_runtime.c"

/* test_names -- tests that LINK against the built objects, and so run on
 * whichever host builds. Everything here is a pure unit reached through a
 * public header: a URL parser, an asset matcher. Nothing in this list touches
 * a registry, a network or a package manager.
 *
 * unity_test_names -- tests that link nothing and INCLUDE what they read
 * instead, because what they read is static to its unit. They run everywhere
 * too; the difference is only how they are put together, and it is forced --
 * linking them against the object built from the same source would define it
 * twice. */
static const char *test_names[] = {
    "net_parse_test",
    "artifact_test",
    "tls_url_test",
    "archive_test",
};
#define TEST_COUNT (sizeof(test_names) / sizeof(test_names[0]))

static const char *unity_test_names[] = {
    "wintweak_test",
};
#define UNITY_TEST_COUNT \
    (sizeof(unity_test_names) / sizeof(unity_test_names[0]))

/* posix_test_names -- tests of the POSIX-only units, which cannot be linked
 * the way the ones above are.
 *
 * A test under lib/uv includes the .c files it needs directly (a unity build)
 * and links nothing else at all, which is also why these tests can reach
 * static helpers the header does not export. The behaviour tests below do the
 * same for a different reason: they drive build/osr as a subprocess, so they
 * must not be linked to any of it.
 */
static const char *posix_test_names[] = {
    "uv_journal_test", "bench_test",
    /* The behaviour tests (test/harness.c). They link nothing at all -- they
     * drive build/osr as a subprocess and assert what it did to a sandboxed
     * box -- which is why they belong here rather than with the tests that
     * link the lib objects: a black-box test of what a unit must do should
     * not break when the unit is renamed or split. */
    "service_test", "preflight_test", "apply_test", "pkg_test", "nerdfont_test",
    "net_test", "git_test", "reload_test", "migrate_test", "zsh_test",
    "gnome_test", "gnome_modules_test", "logging_test", "detect_test",
    "gpu_drivers_test", "audio_test", "swap_test", "fans_test", "log_test",
    "ui_test", "state_test", "testrun_test", "user_test", "theme_test",
    "theme_layers_test", "wallpaper_test", "config_test", "terminals_test",
    "build_test", "apps_test", "desktop_test", "weston_rdp_test",
    "install_test", "modules_test", "yaml_test", "update_test"
};
#define POSIX_TEST_COUNT \
    (sizeof(posix_test_names) / sizeof(posix_test_names[0]))

/* --- picking the compiler --------------------------------------------
 *
 * $CC still wins outright, and is still a command line rather than a bare
 * program name: "zig cc", "ccache gcc" and "gcc -m32" are all ordinary
 * values, so it gets split on spaces once and kept as words.
 *
 * What is new is what happens when $CC is unset. It used to mean "the same
 * family of compiler that built nob", which is safe but slow: gcc takes
 * about two seconds over this tree where tcc takes a tenth of one, and for
 * a build that runs on the way to every `osr` invocation that gap is the
 * whole cost of the build. So instead, walk cc_ladder in order and take the
 * first entry that can actually compile and link a program on this host.
 *
 * The probe is deliberately shallow -- it proves a candidate exists, runs,
 * and speaks our flag dialect, not that it can digest every header this
 * tree includes. A compiler that passes the probe and then fails the real
 * build is exactly what $CC is there to override.
 *
 * A probe costs a process spawn, which is more than an already-up-to-date
 * build otherwise spends, so the answer is remembered in build/cc.detected
 * and reused from then on. `nob clean` throws it away, which is also how
 * you get a newly installed compiler noticed.
 */
#if defined(_MSC_VER)
#define DEFAULT_CC "cl.exe"
#elif defined(__clang__)
#define DEFAULT_CC "clang"
#elif defined(__GNUC__)
#define DEFAULT_CC "gcc"
#else
#define DEFAULT_CC "cc"
#endif

/* cc_ladder -- fastest first, and DEFAULT_CC last. That tail matters on a
 * host where none of the names ahead of it resolve -- an MSVC-only Windows
 * box, say: whatever compiled nob demonstrably exists here, so it is the
 * one candidate that cannot leave us with nothing. */
static const char *cc_ladder[] = { "tcc",    "clang", "gcc",
                                   "zig cc", "cc",    DEFAULT_CC };
#define CC_LADDER_COUNT (sizeof(cc_ladder) / sizeof(cc_ladder[0]))

#define CC_DETECTED  BUILD_DIR "/cc.detected"
#define CC_STAMP     BUILD_DIR "/cc.stamp"
#define CC_PROBE_SRC BUILD_DIR "/cc_probe.c"
#define CC_PROBE_OBJ BUILD_DIR "/cc_probe.o"
#define CC_PROBE_BIN BUILD_DIR "/cc_probe" HOST_EXE

/* DEV_NULL -- where a probe's own diagnostics go. A candidate that fails is
 * the expected case here, not something to report. */
#ifdef _WIN32
#define DEV_NULL "NUL"
#else
#define DEV_NULL "/dev/null"
#endif

/* split_words -- "zig cc" -> {"zig", "cc"}, returning the count. The words
 * point into a copy of s that is leaked on purpose: it has to outlive the
 * call, and it lives exactly as long as the run does. */
#define CC_MAX_WORDS 16
static size_t split_words(const char *s, const char **out, size_t max) {
    char *buf = (char *)malloc(strlen(s) + 1);
    char *p;
    size_t n = 0;
    NOB_ASSERT(buf != NULL);
    strcpy(buf, s);
    for (p = buf; *p;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        NOB_ASSERT(n < max);
        out[n++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    return n;
}

/* is_msvc_name -- does this program name speak MSVC's flag dialect (/W4,
 * /c, /Fo) rather than gcc/clang's? True for "cl", "clang-cl" and cross
 * spellings ending in "-cl"; deliberately false for plain "clang", which
 * takes gcc flags.
 */
static bool is_msvc_name(const char *c) {
    const char *base = c;
    const char *p;
    size_t len;
    for (p = c; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".exe") == 0) len -= 4;
    if (len < 2 || strncmp(base + len - 2, "cl", 2) != 0) return false;
    return len == 2 || base[len - 3] == '-';
}

/* cc_probe -- can `candidate` build a program at all? Compile *and* link,
 * because the interesting failure is not "no such program": a compiler
 * whose runtime library is missing compiles a translation unit perfectly
 * well and only falls over at the link. */
static bool cc_probe(const char *candidate) {
    const char *words[CC_MAX_WORDS];
    size_t n = split_words(candidate, words, CC_MAX_WORDS);
    Nob_Log_Level saved = nob_minimal_log_level;
    Nob_Cmd cmd = { 0 };
    bool ok;
    size_t i;
    if (n == 0) return false;
    for (i = 0; i < n; i++) nob_cmd_append(&cmd, words[i]);
    if (is_msvc_name(words[0])) {
        cmd_append_args(&cmd, "/nologo", CC_PROBE_SRC, "/Fo" CC_PROBE_OBJ,
                        "/Fe" CC_PROBE_BIN, NULL);
    } else {
        cmd_append_args(&cmd, CC_PROBE_SRC, "-o", CC_PROBE_BIN, NULL);
    }
    /* a candidate we are only trying out logs nothing: its "CMD: ..." line is
     * noise, and its failure is an answer, not an [ERROR] */
    nob_minimal_log_level = NOB_NO_LOGS;
    {
        Nob_Cmd_Opt opt = { 0 };
        opt.stdout_path = DEV_NULL;
        opt.stderr_path = DEV_NULL;
        ok = nob_cmd_run_opt(&cmd, opt);
    }
    nob_minimal_log_level = saved;
    return ok;
}

/* cc_probe_cleanup -- the scratch files are the probe's, not the build's, so
 * drop them once the walk is over and leave build/ holding only real output.
 * Silently: three "deleting ..." lines about files the caller never asked
 * for would be most of what a first build prints. */
static void cc_probe_cleanup(void) {
    Nob_Log_Level saved = nob_minimal_log_level;
    nob_minimal_log_level = NOB_WARNING;
    if (nob_file_exists(CC_PROBE_SRC) > 0) nob_delete_file(CC_PROBE_SRC);
    if (nob_file_exists(CC_PROBE_OBJ) > 0) nob_delete_file(CC_PROBE_OBJ);
    if (nob_file_exists(CC_PROBE_BIN) > 0) nob_delete_file(CC_PROBE_BIN);
    nob_minimal_log_level = saved;
}

/* cc_detect -- the cached ladder walk. Returns a string that lives for the
 * rest of the run. */
static const char *cc_detect(void) {
    Nob_String_Builder sb = { 0 };
    size_t i;

    if (nob_file_exists(CC_DETECTED) > 0
        && nob_read_entire_file(CC_DETECTED, &sb) && sb.count > 0) {
        while (sb.count > 0 && (unsigned char)sb.items[sb.count - 1] <= ' ')
            sb.count--;
        nob_sb_append_null(&sb);
        if (sb.count > 1) return sb.items; /* leaked on purpose, as above */
    }
    nob_sb_free(sb);

    /* the probe writes a source file and a binary, so it needs build/ --
     * which on a first-ever run does not exist yet. */
    if (!mkdir_if_needed(BUILD_DIR)) return DEFAULT_CC;
    if (!nob_write_entire_file(CC_PROBE_SRC, "int main(void) { return 0; }\n",
                               29))
        return DEFAULT_CC;

    for (i = 0; i < CC_LADDER_COUNT; i++) {
        if (!cc_probe(cc_ladder[i])) continue;
        cc_probe_cleanup();
        nob_log(NOB_INFO,
                "compiler: %s (set $CC to override, `nob clean` to re-detect)",
                cc_ladder[i]);
        return cc_ladder[i];
    }
    cc_probe_cleanup();
    nob_log(NOB_WARNING,
            "no compiler on the preferred list works here; trying %s anyway",
            DEFAULT_CC);
    return DEFAULT_CC;
}

/* cc_autodetected -- false when $CC named the compiler. Only a detected one
 * is worth writing to build/cc.detected; caching an explicit $CC there would
 * make a one-off "CC=gcc nob" stick around for every later run. */
static bool cc_autodetected = false;

static const char *cc(void) {
    static const char *cached = NULL;
    const char *env;
    if (cached != NULL) return cached;
    env = getenv("CC");
    if (env != NULL && *env != '\0') {
        cached = env;
        return cached;
    }
    cc_autodetected = true;
    cached = cc_detect();
    return cached;
}

/* $CC is a command line, not just a program name, so split it once and keep
 * the words -- exec takes one program plus separate arguments. */
static const char *cc_words[CC_MAX_WORDS];
static size_t cc_word_count = 0;

static void cc_split(void) {
    if (cc_word_count > 0) return;
    cc_word_count = split_words(cc(), cc_words, CC_MAX_WORDS);
    NOB_ASSERT(cc_word_count > 0);
}

/* cc_prog -- the program $CC names, without its arguments. */
static const char *cc_prog(void) {
    cc_split();
    return cc_words[0];
}

static void append_cc(Nob_Cmd *cmd) {
    size_t i;
    cc_split();
    for (i = 0; i < cc_word_count; i++) nob_cmd_append(cmd, cc_words[i]);
}

static bool is_msvc(void) { return is_msvc_name(cc_prog()); }

/* --- what we are building FOR ----------------------------------------
 *
 * nob.c used to assume the host it runs on is the system it builds for, so
 * every Windows decision (the module list, the .exe suffix, the -DWINVER
 * floor, -lwininet) was a `#ifdef _WIN32` on nob's own compilation. That
 * assumption cost the XP tier: XP cannot host a current toolchain, so the
 * only way to produce an XP binary is to cross-compile one from Linux, and
 * a compile-time #ifdef cannot express that.
 *
 * The target is read from $CC instead, which is the thing that actually
 * decides it: a mingw-w64 cross driver (i686-w64-mingw32-gcc) or any cl
 * spelling produces Windows objects wherever it runs. NOB_TARGET=windows|posix
 * overrides, for a toolchain whose name says nothing (a wrapper script, a
 * pinned XP driver under some other name -- see PLAN_UNIVERSAL.md).
 *
 * XP specifically needs the 32-bit driver (i686-, not x86_64-); the flags
 * below are the same either way, so nothing here enforces it.
 */
static bool target_windows(void) {
    const char *env = getenv("NOB_TARGET");
    const char *prog;
    if (env != NULL && *env != '\0') return strcmp(env, "windows") == 0;
    if (is_msvc()) return true;
    prog = cc_prog();
    if (strstr(prog, "mingw") != NULL || strstr(prog, "cygwin") != NULL)
        return true;
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

/* target_needs_own_tls -- does the system this build targets lack a TLS the
 * program can use, so that it has to carry thirdparty/bearssl.h along?
 *
 * One tier does by default: legacy Windows, whose schannel stops at TLS 1.0
 * and whose WinINet therefore cannot finish a handshake with a current host
 * (see lib/tls.c). Everything else -- modern Windows through WinINet, POSIX
 * through curl or wget -- already has one, and building BearSSL for those by
 * default would compile the tree's most expensive unit to produce code no
 * ordinary run reaches.
 *
 * NOB_TLS=1 builds it into ANY target, Windows or POSIX. That is not a
 * Windows-only stack: on POSIX lib/fetch.c uses it for https:// when the box
 * has no curl, wget or busybox at all, which used to be a hard error.
 *
 * The tier is read off the target the same way target_windows() reads the
 * system: from the toolchain's name. XP needs the 32-bit driver, so an
 * i686-/i386- prefixed mingw cross-compiler is the XP tier and an x86_64- one
 * is not -- a 64-bit image does not load on 32-bit XP at all. Anything whose
 * name settles nothing (cl, a bare gcc on a Windows host, a wrapper script)
 * is taken to be a modern target, which is the safe way round: the cost of
 * being wrong is HTTPS falling back to WinINet, not a build that fails.
 *
 * NOB_TLS=1 forces it in, NOB_TLS=0 forces it out, for the targets the name
 * cannot settle and for measuring what it costs.
 */
/* target_needs_own_archive -- the mirror of target_needs_own_tls with the
 * default the other way up. Every tier opens archives and the tiers with no
 * extractor at all (Windows XP, a minimal POSIX box) are exactly the ones
 * that cannot ask for a build flag, so this is on unless NOB_ARCHIVE=0 turns
 * it off -- which is a dev convenience, the vendored decoders being the
 * slowest units in the tree, not a supported way to ship. */
static bool target_needs_own_archive(void) {
    const char *env = getenv("NOB_ARCHIVE");
    if (env != NULL && *env != '\0') return strcmp(env, "0") != 0;
    return true;
}

static bool target_needs_own_tls(void) {
    const char *env = getenv("NOB_TLS");
    const char *prog;
    if (env != NULL && *env != '\0') return strcmp(env, "0") != 0;
    if (!target_windows()) return false;
    prog = cc_prog();
    return strstr(prog, "i686") != NULL || strstr(prog, "i386") != NULL;
}

/* target_runnable -- can this host execute what the build produces? False
 * exactly when cross-compiling, which is what makes `nob test` build the test
 * binaries and stop rather than try to exec a PE on Linux. */
static bool target_runnable(void) {
#ifdef _WIN32
    return target_windows();
#else
    return !target_windows();
#endif
}

/* exe -- the TARGET's executable suffix (HOST_EXE is the host's). */
static const char *exe(void) { return target_windows() ? ".exe" : ""; }

/* --- the modules -------------------------------------------------------
 *
 * A module is one file, and everything the build and the registry need to
 * know of it is in that file, as rows of macros (lib/module.h):
 *
 *   OSR_MODULE("mako", mako, OSR_POSIX, THEMABLE)
 *   OSR_NEED("desktop", "!=", "gnome", NEED_HINT)
 *
 * The rows are copied, not understood: the compiler reads them out of
 * MODULES_GEN, and a #line before each sends its errors to the module. What
 * is looked at here is only which system a module is for. */
static const char *all_modules[MAX_MODULES];
static size_t all_module_count = 0;
static const char *target_modules[MAX_MODULES];
static size_t target_module_count = 0;

/* actions -- compiler/linker commands actually issued this run; 0 means
 * everything was already up to date and main() says so. */
static size_t actions = 0;

/* find_module -- one file under modules/, kept when it is a module: the
 * folders there hold data and programs built on the riced machine. */
static bool find_module(Nob_Walk_Entry entry) {
    const char *base = nob_path_name(entry.path);
    size_t len = strlen(base);

    if (entry.type == NOB_FILE_DIRECTORY) {
        if (entry.level > 0) *entry.action = NOB_WALK_SKIP;
        return true;
    }
    if (len < 3 || strcmp(base + len - 2, ".c") != 0) return true;
    if (all_module_count == MAX_MODULES) {
        nob_log(NOB_ERROR, "more than %d modules: raise MAX_MODULES",
                MAX_MODULES);
        return false;
    }
    all_modules[all_module_count++] =
        nob_temp_strdup(nob_temp_sprintf("modules/%s", base));
    return true;
}

/* by_module_name -- qsort order: by name, so that clang comes before
 * clang-23, which '.' and '-' in the file names would swap. */
static int by_module_name(const void *a, const void *b) {
    const char *x = *(const char *const *)a;
    const char *y = *(const char *const *)b;
    size_t n = strlen(x) - 2, m = strlen(y) - 2;
    int c = strncmp(x, y, n < m ? n : m);
    return c != 0 ? c : (n > m) - (n < m);
}

/* find_modules -- fill all_modules, once per run. */
static bool find_modules(void) {
    if (all_module_count > 0) return true;
    if (!nob_walk_dir("modules", find_module)) return false;
    qsort(all_modules, all_module_count, sizeof(all_modules[0]),
          by_module_name);
    return true;
}

/* row_end -- just past the ')' that closes the row at p, which may be
 * wrapped over several lines; NULL when nothing does. */
static const char *row_end(const char *p) {
    int depth = 0;
    bool quoted = false;

    for (; *p; p++) {
        if (*p == '"') quoted = !quoted;
        if (quoted) continue;
        if (*p == '(') depth++;
        if (*p == ')' && --depth == 0) return p + 1;
    }
    return NULL;
}

/* has_word -- does the text from p to end contain word? */
static bool has_word(const char *p, const char *end, const char *word) {
    size_t n = strlen(word);
    for (; p + n <= end; p++)
        if (strncmp(p, word, n) == 0) return true;
    return false;
}

/* row_string -- the n-th string literal of the row at p, counted from 0; ""
 * when it has fewer. */
static const char *row_string(const char *p, const char *end, int n) {
    for (; p < end; p++) {
        const char *close;
        if (*p != '"') continue;
        close = strchr(p + 1, '"');
        if (close == NULL) break;
        if (n-- == 0)
            return nob_temp_sprintf("%.*s", (int)(close - p - 1), p + 1);
        p = close;
    }
    return "";
}

/* --- modules that need modules ------------------------------------------
 *
 * module_links holds every OSR_NEED("module", "==", "<to>", ...) with the
 * module it is a need of, and one { name, NULL } for each module. Checked
 * here, whatever the system and the distro, so that a loop or a misspelled
 * name is a build error at the row's author rather than a surprise on the one
 * machine where it matters. */
typedef struct {
    const char *from;
    const char *to;
    const char *where; /* "<file>:<line>" */
} Link;
static Link module_links[4 * MAX_MODULES];
static size_t module_link_count = 0;

/* add_link -- remember what the row at p says of modules; from is the module
 * its file has named last. */
static bool add_link(const char *p, const char *end, const char **from,
                     const char *where) {
    Link *l = &module_links[module_link_count];
    bool module = strncmp(p, "OSR_MODULE(", 11) == 0;

    if (module) *from = row_string(p, end, 0);
    if (!module && strcmp(row_string(p, end, 0), "module") != 0) return true;
    if (strncmp(p, "OSR_RELEASE(", 12) == 0) return true;
    if (module_link_count == sizeof(module_links) / sizeof(module_links[0])) {
        nob_log(NOB_ERROR, "too many modules: raise MAX_MODULES");
        return false;
    }
    l->from = *from;
    l->to = module ? NULL : row_string(p, end, 2);
    l->where = where;
    module_link_count++;
    return true;
}

/* is_module -- is there a module called name? */
static bool is_module(const char *name) {
    size_t i;
    for (i = 0; i < module_link_count; i++)
        if (module_links[i].to == NULL
            && strcmp(module_links[i].from, name) == 0)
            return true;
    return false;
}

/* finds_loop -- follow what name needs; true, and said, when that leads back to
 * a module of path ("a -> b"), which ends in name. */
static bool finds_loop(const char *name, const char *path) {
    size_t i;

    for (i = 0; i < module_link_count; i++) {
        const Link *l = &module_links[i];
        const char *next;

        if (l->to == NULL || strcmp(l->from, name) != 0) continue;
        next = nob_temp_sprintf("%s-> %s ", path, l->to);
        if (strstr(path, nob_temp_sprintf(" %s ", l->to)) != NULL) {
            nob_log(NOB_ERROR, "%s: modules need each other in a loop:%s",
                    l->where, next);
            return true;
        }
        if (finds_loop(l->to, next)) return true;
    }
    return false;
}

/* links_ok -- does every needed module exist, and is there no loop? */
static bool links_ok(void) {
    size_t i;

    for (i = 0; i < module_link_count; i++) {
        const Link *l = &module_links[i];
        if (l->to != NULL && !is_module(l->to)) {
            nob_log(NOB_ERROR, "%s: there is no module called '%s'", l->where,
                    l->to);
            return false;
        }
    }
    for (i = 0; i < module_link_count; i++)
        if (module_links[i].to == NULL
            && finds_loop(module_links[i].from,
                          nob_temp_sprintf(" %s ", module_links[i].from)))
            return false;
    return true;
}

/* row_error -- why the row at p cannot be used, or NULL. A file's first row
 * must name the module after the file: one copied from another module and not
 * renamed would otherwise register that one twice and itself never. */
static const char *row_error(const char *path, const char *p, bool first) {
    const char *base = nob_path_name(path);
    const char *want =
        nob_temp_sprintf("OSR_MODULE(\"%.*s\",", (int)strlen(base) - 2, base);

    if (row_end(p) == NULL) return "this row is never closed";
    if (first && strncmp(p, want, strlen(want)) != 0)
        return nob_temp_sprintf("the first row must be %s ...)", want);
    return NULL;
}

/* is_row -- does a module's row start at p? */
static bool is_row(const char *p) {
    return strncmp(p, "OSR_MODULE(", 11) == 0 || strncmp(p, "OSR_NEED(", 9) == 0
           || strncmp(p, "OSR_RELEASE(", 12) == 0;
}

/* copy_rows -- append the rows of the module at path, whose source is text,
 * to out. *mine is set when one of them is for the target system. */
static bool copy_rows(const char *path, const char *text,
                      Nob_String_Builder *out, bool *mine) {
    const char *target = target_windows() ? "OSR_WINDOWS" : "OSR_POSIX";
    const char *p = text;
    const char *name = "";
    unsigned long line = 1;
    bool first = true;

    *mine = false;
    while (*p) {
        if (is_row(p)) {
            const char *end = row_end(p);
            const char *wrong = row_error(path, p, first);
            if (wrong != NULL) {
                nob_log(NOB_ERROR, "%s:%lu: %s", path, line, wrong);
                return false;
            }
            first = false;
            if (!add_link(p, end, &name,
                          nob_temp_sprintf("%s:%lu", path, line)))
                return false;
            if (has_word(p, end, target) || has_word(p, end, "OSR_BOTH"))
                *mine = true;

            nob_sb_append_cstr(
                out, nob_temp_sprintf("#line %lu \"%s\"\n", line, path));
            for (; p < end; p++) {
                if (*p == '\n') line++;
                nob_da_append(out, *p);
            }
            nob_da_append(out, '\n');
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
        line++;
    }
    if (first)
        nob_log(NOB_ERROR, "%s: no OSR_MODULE row (see lib/module.h)", path);
    return !first;
}

/* write_if_changed -- write path unless it holds exactly this already, so
 * that what includes it is not compiled again for nothing. */
static bool write_if_changed(const char *path, Nob_String_Builder *out) {
    Nob_String_Builder old = { 0 };
    bool same = nob_file_exists(path) == 1 && nob_read_entire_file(path, &old)
                && old.count == out->count
                && memcmp(old.items, out->items, out->count) == 0;

    nob_sb_free(old);
    if (same) return true;
    nob_log(NOB_INFO, "GEN      %s", path);
    actions++;
    return nob_write_entire_file(path, out->items, out->count);
}

/* load_modules -- read every module's rows: MODULES_GEN is written from them,
 * and target_modules filled with the ones to compile. */
static bool load_modules(void) {
    Nob_String_Builder out = { 0 };
    Nob_String_Builder text = { 0 };
    size_t i;
    bool ok = find_modules();

    target_module_count = 0;
    module_link_count = 0;
    nob_sb_append_cstr(
        &out, "/* Generated by nob.c from modules/ -- do not edit. */\n");
    for (i = 0; ok && i < all_module_count; i++) {
        bool mine;
        text.count = 0;
        ok = nob_read_entire_file(all_modules[i], &text);
        if (!ok) break;
        nob_sb_append_null(&text);
        ok = copy_rows(all_modules[i], text.items, &out, &mine);
        if (ok && mine) target_modules[target_module_count++] = all_modules[i];
    }
    ok = ok && links_ok() && mkdir_if_needed(BUILD_DIR)
         && write_if_changed(MODULES_GEN, &out);
    nob_sb_free(out);
    nob_sb_free(text);
    return ok;
}

/* target_srcs -- what the system being built for adds to core_srcs: its own
 * list, the TLS units when this target carries its own TLS, and its modules,
 * which load_modules() must have read. The length goes to the out parameter.
 */
static const char **target_srcs(size_t *count) {
    static const char *srcs[MAX_HOST_SRCS];
    const char **base = target_windows() ? win_srcs : posix_srcs;
    size_t base_count = target_windows() ? WIN_SRCS_COUNT : POSIX_SRCS_COUNT;
    size_t n = 0;
    size_t i;

    if (target_needs_own_tls())
        for (i = 0; i < TLS_SRCS_COUNT; i++) srcs[n++] = tls_srcs[i];
    for (i = 0; i < base_count; i++) srcs[n++] = base[i];
    for (i = 0; i < target_module_count; i++) srcs[n++] = target_modules[i];
    *count = n;
    return srcs;
}

/* cc_basename_is -- is $CC's program name (path stripped) exactly `name`?
 * The compilers below are each recognized this way: what dialect a front end
 * speaks is not something a probe can ask it, and the name is what the user
 * typed. */
static bool cc_basename_is(const char *name) {
    const char *prog = cc_prog();
    const char *base = prog;
    const char *p;
    for (p = prog; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return strcmp(base, name) == 0;
}

/* is_chibicc -- does $CC name chibicc, with or without a path and flags?
 * chibicc is deliberately absent from cc_ladder: it is a self-hosting toy
 * compiler that searches /usr/include but not the compiler-private
 * directory where stddef.h actually lives on a glibc host, and it cannot
 * parse GCC's own stdarg.h (`typedef __builtin_va_list __gnuc_va_list;`).
 * Left alone, `CC=chibicc` dies on the first real system header with a
 * "stddef.h: cannot open file" that reads like a missing file, not a
 * missing capability -- so say so up front. */
static bool is_chibicc(void) { return cc_basename_is("chibicc"); }

/* is_faucc -- does $CC name faucc (FAUcc, the FAU machine's C compiler),
 * with or without a path? faucc emits only 16-bit (i286) or 32-bit (i386)
 * Intel code -- there is no 64-bit backend -- and its cc1 predates most of
 * what a modern glibc header does, so it needs its own flag dialect (see
 * append_common_flags) and its own early warning (see check_cc_detection). */
static bool is_faucc(void) { return cc_basename_is("faucc"); }

/* is_pcc -- does $CC name pcc (Portable C Compiler), with or without a path?
 * pcc advertises __GNUC__ but does not understand every glibc attribute: it
 * warns "unsupported attribute `__cold__'" on stdlib.h/stdio.h on every
 * translation unit. Scoped here (not in append_common_flags for every
 * compiler) because gcc/clang builds want real attribute diagnostics. */
static bool is_pcc(void) { return cc_basename_is("pcc"); }

/* is_lcc -- does $CC name lcc (Fraser & Hanson's retargetable C compiler),
 * with or without a path? lcc's driver does not speak gcc's flag dialect at
 * all: it reads -Wall as -Wa<ll> (an assembler flag "ll" that GNU as then
 * fails to open), and any option it does not recognize before -c is silently
 * treated as a linker input file. So lcc gets its own branch of
 * append_common_flags below. Deliberately absent from cc_ladder (it is a
 * 32-bit-only i386 C89 compiler a user picks explicitly, never a default).
 */
static bool is_lcc(void) { return cc_basename_is("lcc"); }

/* is_cproc -- does $CC name cproc (the QBE-backed C compiler)? cproc's driver
 * accepts gcc's -std/-W.../-O spellings but has no -w at all ("cproc: unknown
 * option '-w'"), which is otherwise how the vendored amalgamations are built.
 * See append_common_flags_for. */
static bool is_cproc(void) { return cc_basename_is("cproc"); }

/* is_tcc -- does $CC name tcc? tcc ships no <limits.h> of its own, and a libc
 * is entitled to expect one: Termux/bionic's <limits.h> defines the POSIX
 * limits and then `#include_next <limits.h>` for CHAR_BIT/INT_MAX/LONG_MAX,
 * which under tcc reaches nothing -- so every TU that wants INT_MAX fails
 * ("'INT_MAX' undeclared" out of thirdparty/yaml.h). Bionic also spells
 * <wchar.h>'s result constants as a C23 enum tcc cannot parse. compat/tcc
 * holds a C99 stand-in for each of those headers and this is what puts it on
 * the include path; see append_common_flags_for. Harmless elsewhere: each
 * file defers to the real header or guards every define it makes. */
static bool is_tcc(void) { return cc_basename_is("tcc"); }

/* check_cc_detection -- runs on every invocation; the dialect pick is the
 * one thing here that silently produces a garbage command line if wrong. */
static void check_cc_detection(void) {
    if (is_chibicc()) {
        nob_log(
            NOB_WARNING,
            "CC=%s: chibicc cannot compile this tree against glibc/GCC headers "
            "(no include path to stddef.h; cannot parse GCC's stdarg.h). "
            "Use tcc, gcc or clang.",
            cc());
    }
    if (is_faucc()) {
        nob_log(
            NOB_WARNING,
            "CC=%s: faucc is 32-bit-only (-b i386) and its cc1 cannot consume "
            "this host's glibc/GCC headers (no __builtin_bswap*/__builtin_expect, "
            "no casts in constant expressions). The flags below are faucc-correct, "
            "but any TU that includes a system header still fails at cc1. "
            "Use tcc, gcc or clang for a full build.",
            cc());
    }
    NOB_ASSERT(is_msvc_name("cl"));
    NOB_ASSERT(is_msvc_name("cl.exe"));
    NOB_ASSERT(is_msvc_name("C:\\VC\\bin\\cl.exe"));
    NOB_ASSERT(is_msvc_name("clang-cl"));
    NOB_ASSERT(!is_msvc_name("clang"));
    NOB_ASSERT(!is_msvc_name("gcc"));
    NOB_ASSERT(!is_msvc_name("/usr/bin/x86_64-w64-mingw32-gcc"));
    {
        const char *w[CC_MAX_WORDS];
        NOB_ASSERT(split_words("gcc", w, CC_MAX_WORDS) == 1);
        NOB_ASSERT(split_words("  zig   cc ", w, CC_MAX_WORDS) == 2
                   && strcmp(w[1], "cc") == 0);
        NOB_ASSERT(split_words("", w, CC_MAX_WORDS) == 0);
    }
}

/* unoptimized_src -- sources built at -O0 on purpose.
 *
 * Both are vendored, and both for the same reason: they are the two most
 * expensive units in the tree to optimize, and what optimizing them buys is
 * throughput this tool cannot measure.
 *
 * lib/yaml.c is the parser's 13k-line implementation -- gcc -O2 spends about
 * 3.4s on it, more than three times the next-slowest file, where -O0 costs
 * 0.7s, and it reads configuration files of a few kilobytes.
 *
 * lib/bearssl.c is 63k lines, and the work it does is bounded by a socket:
 * a download waits on the network, not on the cipher. Move either back if a
 * profile ever disagrees.
 *
 * The dialects that ignore -O flags anyway (lcc invokes its compiler bare,
 * faucc documents -O as accepted-and-ignored) are unaffected either way.
 */
static bool unoptimized_src(const char *src) {
    return src != NULL
           && (strcmp(src, "lib/yaml.c") == 0
               || strcmp(src, "lib/bearssl.c") == 0);
}

/* vendored_src -- the units that carry an amalgamated thirdparty header.
 * Upstream code: compiled, never edited, so its warnings are not this tree's
 * to fix and are turned off rather than read past on every build. Note what
 * is NOT here -- lib/rar_shim.c is ours, and lib/yaml.c is not either,
 * because thirdparty/yaml.h is included tree-wide and its warnings would
 * have to be silenced everywhere or nowhere. */
static bool vendored_src(const char *src) {
    static const char *units[] = {
        "lib/bearssl.c", "lib/lzmasdk.c", "lib/miniz.c",
        "lib/bzip2.c",   "lib/zstd.c",    "lib/rar.c",
    };
    size_t i;
    if (src == NULL) return false;
    for (i = 0; i < sizeof(units) / sizeof(units[0]); i++)
        if (strcmp(src, units[i]) == 0) return true;
    return false;
}

/* append_common_flags -- the same std/warning/XP-floor flags every binary
 * this script produces is built with, in whichever dialect $CC speaks. XP
 * floor: see PLAN_UNIVERSAL.md's toolchain matrix -- checked today against
 * an ordinary current mingw-w64; the pinned XP toolchain itself is still
 * long-away-planned (Task 0.1).
 */
static void append_common_flags_for(Nob_Cmd *cmd, const char *src) {
    /* -O0 rather than -O2 for one file, and emitted in place of it rather
     * than after it: "the last -O wins" is how gcc, clang and tcc behave,
     * but it is not a rule every compiler follows, and a line carrying both
     * levels is ambiguous to read besides. See unoptimized_src. */
    bool o0 = src && unoptimized_src(src);
    append_cc(cmd);
    /* Ahead of the system include dir, so tcc's missing <limits.h> is found
     * before the libc header that expects it to exist. Every dialect branch
     * below returns, so it goes here -- and only for tcc, which is the one
     * front end in the ladder that ships no such header. */
    if (is_tcc()) nob_cmd_append(cmd, "-Icompat/tcc");
    if (is_msvc()) {
        /* No /std: equivalent to -std=c89 -- MSVC's C mode is already C89
         * plus extensions and /Za (the closest thing) is long discouraged.
         * /wd4505 is -Wno-unused-function; the CRT one silences the
         * fopen/getenv "deprecation" that C89 code cannot avoid. cl only
         * ever targets Windows, so the XP defines are unconditional here. */
        cmd_append_args(cmd, "/nologo", vendored_src(src) ? "/W0" : "/W4",
                        o0 ? "/Od" : "/O2", NULL);
        cmd_append_args(cmd, "/wd4505", "/D_CRT_SECURE_NO_WARNINGS", NULL);
        cmd_append_args(cmd, "/DWINVER=0x0501", "/D_WIN32_WINNT=0x0501", NULL);
        if (target_needs_own_tls()) nob_cmd_append(cmd, "/DOSR_HAVE_BEARSSL");
        if (target_needs_own_archive())
            nob_cmd_append(cmd, "/DOSR_HAVE_ARCHIVE");
        return;
    }
    if (is_faucc()) {
        /* faucc rejects every gcc dialect/warning flag we use elsewhere
         * (-std=c89, -Wall, -Wextra, -pedantic, -Wno-unused-function) and
         * has no 64-bit backend at all, so the 32-bit one is the only
         * choice for this tree. -b i386 is the architecture selector
         * (i286 would be 16-bit); -O level is accepted but ignored by
         * faucc's own man page. Its cc1 then still fails on any TU that
         * pulls in a system header -- see check_cc_detection. */
        cmd_append_args(cmd, "-b", "i386", "-O", "2", NULL);
        return;
    }
    if (is_lcc()) {
        /* lcc's driver (see is_lcc) does not understand -std/-Wall/-Wextra/
         * -pedantic/-O2: -Wall becomes -Wa<ll> and breaks the assembler, and
         * unrecognized options before -c are treated as linker inputs. The
         * patched driver (modules/src/lcc-linux.c) already forces -std=c89 on
         * its own cpp line and lcc optimizes by default, so the compiler is
         * invoked bare -- append_cc(cmd) above already put it on the line. */
        return;
    }
    if (is_cproc()) {
        /* cproc preprocesses with an external `cpp -undef` (its config.h
         * preprocesscmd), and the cpp it finds is gcc's -- whose <limits.h>
         * comes first on the include path and spells CHAR_BIT, SHRT_MAX and
         * the rest as the __CHAR_BIT__/__SHRT_MAX__ builtins that -undef just
         * removed. Undefined identifiers are 0 in #if, so thirdparty/zstd.h's
         * "char must be exactly 8-bit" checks fail on a host where char is
         * eight bits. cproc's own configure defines the __SIZEOF_* half of
         * this set for the same reason (its comment: "used by freebsd"); the
         * width macros below are the rest of it. One set of values covers
         * every cproc row: its configure supports lp64 targets only, so long
         * is 64-bit wherever cproc runs at all.
         *
         * Hex, and __LONG_LONG_MAX__ suffixed L rather than LL, to match
         * cproc's own spelling of the two it already defines character for
         * character: cpp compares the token text, so 2147483647 for its
         * 0x7fffffff would be a "redefined" warning on every translation
         * unit. Older cproc defines neither, which is why both stay here. */
        cmd_append_args(cmd, "-D__CHAR_BIT__=8", "-D__SCHAR_MAX__=0x7f",
                        "-D__SHRT_MAX__=0x7fff", "-D__INT_MAX__=0x7fffffff",
                        "-D__LONG_MAX__=0x7fffffffffffffffL", NULL);
        cmd_append_args(cmd, "-D__LONG_LONG_MAX__=0x7fffffffffffffffL",
                        "-D__WCHAR_MAX__=0x7fffffff", NULL);
    }
    if (vendored_src(src)) {
        /* C89 like the rest of the tree -- each thirdparty/amalgamate_*.py
         * rewrites upstream's `//` comments and `inline` away, and nothing
         * else in what they carry is post-C90. Upstream's warnings are
         * upstream's, so they are off rather than read past on every build. */
        cmd_append_args(cmd, "-std=c89", NULL);
        /* cproc has no -w; its own diagnostics on this code are few and it
         * is the one front end that would fail the build over the flag. */
        if (!is_cproc()) nob_cmd_append(cmd, "-w");
        /* pcc's -w does not cover its "unsupported attribute" warning, which
         * glibc's __COLD triggers from stdio.h/stdlib.h on every translation
         * unit -- including these, where upstream's own diagnostics are off.
         * -Wno-attributes is the switch that silences it. */
        if (is_pcc()) nob_cmd_append(cmd, "-Wno-attributes");
        cmd_append_args(cmd, o0 ? "-O0" : "-O2", NULL);
        if (target_windows())
            cmd_append_args(cmd, "-DWINVER=0x0501", "-D_WIN32_WINNT=0x0501",
                            NULL);
        return;
    }
    cmd_append_args(cmd, "-std=c89", "-Wall", "-Wextra", "-pedantic",
                    o0 ? "-O0" : "-O2", NULL);
    /* helpers used only by one platform branch of a file are dead on the
     * other -- that is expected, not a defect. */
    nob_cmd_append(cmd, "-Wno-unused-function");
    /* lib/archive.c is ours and is warned about like the rest of the tree,
     * but it includes the vendored decoder headers, and thirdparty/zstd.h
     * spells its API with `long long` while thirdparty/lzmasdk.h has a
     * commented-out line with an unterminated comment opener inside it. Those
     * two diagnostics are upstream's, from headers -w already covers everywhere
     * else. */
    if (src != NULL && strcmp(src, "lib/archive.c") == 0)
        cmd_append_args(cmd, "-Wno-long-long", "-Wno-comment", NULL);
    /* pcc turns on -Wshadow under -Wall and has no diagnostic pragma to
     * scope it, so the vendored thirdparty/yaml.h (included tree-wide)
     * warns from every TU. gcc/clang do not enable -Wshadow at all under
     * -Wall -Wextra, so nothing is lost by silencing it for pcc only. */
    if (is_pcc()) cmd_append_args(cmd, "-Wno-attributes", "-Wno-shadow", NULL);
    if (target_windows())
        cmd_append_args(cmd, "-DWINVER=0x0501", "-D_WIN32_WINNT=0x0501", NULL);
    /* What lib/tls.c's #ifdef reads: the client half of it is compiled only
     * where the target carries its own TLS -- on either system. */
    if (target_needs_own_tls()) nob_cmd_append(cmd, "-DOSR_HAVE_BEARSSL");
    if (target_needs_own_archive()) nob_cmd_append(cmd, "-DOSR_HAVE_ARCHIVE");
}

static void append_common_flags(Nob_Cmd *cmd) {
    append_common_flags_for(cmd, NULL);
}

/* bin_path -- a program's path in the build directory, with the target's
 * suffix: bin_path("osr") is "build/osr.exe" for a Windows target and
 * "build/osr" otherwise. A function, not a macro, because the suffix is a
 * runtime fact now (see exe). */
static const char *bin_path(const char *name) {
    return nob_temp_sprintf("%s/%s%s", BUILD_DIR, name, exe());
}

/* obj_of -- "lib/net.c" -> "build/obj/lib_net.o". All objects live in one
 * flat directory; the path separators become '_' to keep names unique
 * without having to mirror the directory layout under build/obj.
 * Objects, not one big gcc line per binary, so the shared lib/modules
 * translation units are compiled once in parallel and then linked into all
 * of install/wallpaper/the test binaries.
 */
static const char *build_path_of(const char *src, const char *ext) {
    size_t len = strlen(src);
    char *out = nob_temp_sprintf("%s/%.*s%s", OBJ_DIR, (int)(len - 2), src,
                                 ext); /* strip ".c" */
    char *p;
    for (p = out + sizeof(OBJ_DIR); *p; p++) {
        if (*p == '/' || *p == '\\') *p = '_';
    }
    return out;
}

static const char *obj_of(const char *src) { return build_path_of(src, ".o"); }

/* dep_of -- "lib/net.c" -> "build/obj/lib_net.d", the make-syntax list of
 * headers the compiler saw the last time it built that object. Next to the
 * object on purpose: the two are made together and thrown away together. */
static const char *dep_of(const char *src) { return build_path_of(src, ".d"); }

/* --- incremental builds ---------------------------------------------
 *
 * The rule is the usual make one, done with file timestamps: an object is
 * recompiled only when it is older than something it is made of, a binary
 * relinked only when it is older than its objects. Two runs in a row with
 * nothing edited in between means the second one runs no compiler at all.
 *
 * Every object depends on nob.c as well as its own .c file: the compiler
 * flags live in nob.c, so editing them has to invalidate every object.
 * Headers are tracked per object out of the dependency files the compiler
 * writes (see dep_flag below). deps -- every .h in the tree -- is the
 * fallback for compilers that cannot write those, and for the first build
 * of an object, when no dependency file exists yet: touching any header
 * then rebuilds everything. That over-builds, but it cannot under-build,
 * and under-building is the failure mode that silently links a stale
 * object and costs an afternoon.
 */
static Nob_File_Paths deps = { 0 };
static bool deps_collected = false;
static bool deps_usable = false;

static bool collect_dep(Nob_Walk_Entry entry) {
    size_t len;
    if (entry.type == NOB_FILE_DIRECTORY) {
        const char *base = nob_path_name(entry.path);
        /* build/ is our own output (and holds nob.exe.old after a
         * self-rebuild); .git holds nothing that is ever compiled. */
        if (strcmp(base, BUILD_DIR) == 0 || strcmp(base, ".git") == 0) {
            *entry.action = NOB_WALK_SKIP;
        }
        return true;
    }
    len = strlen(entry.path);
    if (len > 2 && strcmp(entry.path + len - 2, ".h") == 0) {
        nob_da_append(&deps, nob_temp_strdup(entry.path));
    }
    return true;
}

/* unity_srcs -- .c files that are #included by another translation unit
 * rather than compiled on their own.
 *
 * They have to be listed because collect_dep only registers .h files, and for
 * dependency purposes an #included .c IS a header: nothing else records that
 * test/unit_c/uv_journal_test.c is rebuilt when lib/uv/journal.c changes. The
 * failure this prevents is the bad direction -- editing the unit under test
 * and running a test binary compiled from the version before the edit, which
 * reports green about code that no longer exists.
 *
 * Explicit rather than derived by scanning every source for its includes: the
 * set changes about once a year, and a list beside the lists of what IS
 * compiled is the obvious place to look when it does.
 */
static const char *unity_srcs[] = {
    "test/harness.c", /* every test that #includes the harness */
    "lib/common.c",   /* uv_journal_test, bench_test */
    "lib/uv/journal.c", "lib/uv/backend.c",  "lib/uv/generic_opp.c",
    "lib/bench/cpu.c",  "lib/bench/power.c", "lib/bench/util.c",
};
#define UNITY_SRCS_COUNT (sizeof(unity_srcs) / sizeof(unity_srcs[0]))

/* collect_deps -- walk the tree once per run for headers. If the walk
 * fails (an unreadable directory, say) deps_usable stays false and every
 * timestamp check below answers "rebuild": without the full header list
 * we cannot prove anything is up to date, and guessing wrong ships a
 * stale binary. */
static void collect_deps(void) {
    size_t i;
    if (deps_collected) return;
    deps_collected = true;
    deps_usable = nob_walk_dir(".", collect_dep);
    nob_da_append(&deps, "nob.c");
    nob_da_append(&deps, MODULES_GEN);
    for (i = 0; i < UNITY_SRCS_COUNT; i++) nob_da_append(&deps, unity_srcs[i]);
}

/* --- exact header dependencies ---------------------------------------
 *
 * The whole-tree rule above is the fallback, not the plan. When the compiler
 * can write dependency files -- `-MMD -MF x.d`, which gcc, clang, tcc and
 * zig cc all speak -- it is asked to, and then an object depends on the
 * headers it actually included rather than on every header in the tree.
 * Editing thirdparty/yaml.h rebuilds lib/yaml.o; editing lib/ui.h rebuilds
 * the dozen units that include it, not all 190.
 *
 * The flag is probed rather than assumed, once per `clean` and cached in
 * build/cc.deps, because $CC can be anything: MSVC spells this /showIncludes
 * and needs its output parsed, lcc and faucc have no equivalent at all, and
 * a compiler handed a flag it does not know fails the build rather than the
 * probe. Anything that does not answer the probe keeps the old rule, which
 * over-builds but cannot under-build.
 *
 * A missing or unreadable .d also falls back: on the first build of an
 * object there is nothing to read yet, and "no record" must never be read as
 * "no dependencies".
 */
#define CC_DEPS      BUILD_DIR "/cc.deps"
#define CC_PROBE_DEP BUILD_DIR "/cc_probe.d"

/* dep_flag_probe -- does $CC write a dep file when handed `flag -MF path`?
 * Compile-only: the linker has nothing to do with it, and cc_probe() already
 * proved the link works. */
static bool dep_flag_probe(const char *flag) {
    Nob_Log_Level saved = nob_minimal_log_level;
    Nob_Cmd cmd = { 0 };
    bool ok;
    if (!nob_write_entire_file(CC_PROBE_SRC, "int main(void) { return 0; }\n",
                               29))
        return false;
    if (nob_file_exists(CC_PROBE_DEP) > 0) nob_delete_file(CC_PROBE_DEP);
    append_cc(&cmd);
    cmd_append_args(&cmd, flag, "-MF", CC_PROBE_DEP, "-c", CC_PROBE_SRC, "-o",
                    CC_PROBE_OBJ, NULL);
    /* tcc rejects -MMD by design, so a failure here is the answer */
    nob_minimal_log_level = NOB_NO_LOGS;
    {
        Nob_Cmd_Opt opt = { 0 };
        opt.stdout_path = DEV_NULL;
        opt.stderr_path = DEV_NULL;
        ok = nob_cmd_run_opt(&cmd, opt);
    }
    ok = ok && nob_file_exists(CC_PROBE_DEP) > 0;
    if (nob_file_exists(CC_PROBE_DEP) > 0) nob_delete_file(CC_PROBE_DEP);
    cc_probe_cleanup();
    nob_minimal_log_level = saved;
    return ok;
}

/* dep_flag -- the flag this compiler wants, or NULL if it has none.
 *
 * gcc, clang and zig cc take -MMD (deps without the system headers); tcc
 * only knows -MD, which for it means the same thing. The answer is cached
 * in build/cc.deps, next to the detected compiler, so the probe runs once
 * per toolchain rather than once per build. Compilers whose dep output is
 * spelled differently or not at all (MSVC's /showIncludes, lcc, faucc) get
 * NULL and fall back to the whole-tree rule; handing a compiler a flag it
 * does not know fails the build rather than the probe. "no" is what a
 * negative probe records in the cache file, so every return here tests for
 * a real flag (a leading '-') rather than for a non-empty string.
 */
static const char *dep_flag(void) {
    static char cached[8] = "";
    static bool probed = false;
    Nob_String_Builder sb = { 0 };
    if (probed) return cached[0] == '-' ? cached : NULL;
    probed = true;
    if (is_msvc() || is_lcc() || is_faucc()) return NULL;
    if (nob_file_exists(CC_DEPS) > 0 && nob_read_entire_file(CC_DEPS, &sb)
        && sb.count > 0) {
        size_t n =
            sb.count < sizeof(cached) - 1 ? sb.count : sizeof(cached) - 1;
        memcpy(cached, sb.items, n);
        cached[n] = '\0';
        nob_sb_free(sb);
        return cached[0] == '-' ? cached : NULL;
    }
    nob_sb_free(sb);
    if (!mkdir_if_needed(BUILD_DIR)) return NULL;
    if (dep_flag_probe("-MMD"))
        strcpy(cached, "-MMD");
    else if (dep_flag_probe("-MD"))
        strcpy(cached, "-MD");
    else
        strcpy(cached, "no");
    nob_write_entire_file(CC_DEPS, cached, strlen(cached));
    return cached[0] == '-' ? cached : NULL;
}

/* read_dep_file -- the prerequisites one .d file records.
 *
 * The file is a make rule: the object, a colon, then its sources and headers,
 * with "\" before each newline of a wrapped list. Only the right-hand side is
 * wanted, so the scan skips to the first colon that ends a word (a Windows
 * "C:\..." target has one that does not) and then splits on whitespace,
 * treating a lone backslash as more whitespace. A path containing a space is
 * escaped as "\ " by gcc and would split wrongly here; no file in this tree
 * has one, and the failure mode is an extra rebuild rather than a stale one.
 *
 * The tokens point into a buffer reused across calls, so a caller must be
 * done with them before the next call -- needs_compile() is, immediately.
 */
static bool read_dep_file(const char *path, Nob_File_Paths *out) {
    static Nob_String_Builder sb = { 0 };
    char *p;
    if (nob_file_exists(path) <= 0) return false;
    sb.count = 0;
    if (!nob_read_entire_file(path, &sb)) return false;
    nob_sb_append_null(&sb);
    p = sb.items;
    while (
        *p != '\0'
        && !(*p == ':'
             && (p[1] == ' ' || p[1] == '\t' || p[1] == '\n' || p[1] == '\0')))
        p++;
    if (*p == '\0') return false;
    p++;
    out->count = 0;
    while (*p != '\0') {
        char *tok;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'
               || *p == '\\')
            p++;
        if (*p == '\0') break;
        tok = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n'
               && *p != '\r')
            p++;
        if (*p != '\0') *p++ = '\0';
        nob_da_append(out, tok);
    }
    return out->count > 0;
}

/* needs_compile -- is src's object missing, older than src, or older than a
 * header it was built from? A timestamp we could not read (-1) counts as
 * "yes" for the same reason as above.
 *
 * nob.c is checked by hand because no .d will ever list it: the flags live
 * in this file, so editing it has to invalidate every object. */
static Nob_File_Paths dep_items = { 0 };

static bool needs_compile(const char *src) {
    const char *obj = obj_of(src);
    if (nob_needs_rebuild1(obj, src) != 0) return true;
    if (nob_needs_rebuild1(obj, "nob.c") != 0) return true;
    if (dep_flag() && read_dep_file(dep_of(src), &dep_items)) {
        return nob_needs_rebuild(obj, dep_items.items, dep_items.count) != 0;
    }
    collect_deps();
    if (!deps_usable) return true;
    return nob_needs_rebuild(obj, deps.items, deps.count) != 0;
}

/* gen_cacert -- thirdparty/cacert.pem as a C array, so the trust store is
 * inside the binary rather than a file that has to travel beside it. Written
 * only when the PEM is newer than what was generated last, since this is a
 * quarter of a megabyte of source that then has to be compiled.
 *
 * A generator in nob rather than a script: nob is already the one tool this
 * build needs, and adding a Python or awk dependency to a build whose whole
 * point is "a C compiler is enough" would be a poor trade.
 */
static bool gen_cacert(void) {
    Nob_String_Builder pem = { 0 };
    Nob_String_Builder out = { 0 };
    size_t i;
    bool ok;

    if (nob_needs_rebuild1(CACERT_SRC, CACERT_PEM) == 0) return true;
    if (!mkdir_if_needed(BUILD_DIR)) return false;
    if (!nob_read_entire_file(CACERT_PEM, &pem)) return false;

    nob_sb_append_cstr(
        &out,
        "/* Generated by nob.c from " CACERT_PEM " -- do not edit.\n"
        " * The Mozilla CA bundle lib/tls.c decodes into trust anchors; see\n"
        " * thirdparty/VENDOR.md for where it comes from and how to refresh it. */\n"
        "const unsigned char osr_cacert_pem[] = {\n");
    for (i = 0; i < pem.count; i++) {
        nob_sb_append_cstr(
            &out,
            nob_temp_sprintf("%u,%s", (unsigned)(unsigned char)pem.items[i],
                             (i % 20 == 19) ? "\n" : ""));
    }
    nob_sb_append_cstr(
        &out, nob_temp_sprintf(
                  "\n};\nconst unsigned long osr_cacert_pem_len = %luUL;\n",
                  (unsigned long)pem.count));

    nob_log(NOB_INFO, "GEN      %s", CACERT_SRC);
    actions++;
    ok = nob_write_entire_file(CACERT_SRC, out.items, out.count);
    nob_sb_free(pem);
    nob_sb_free(out);
    return ok;
}

/* host_objs -- every object that goes into the one binary: main's, the core's,
 * and this system's own list. Returns how many were written. */
static size_t host_objs(const char **objs, const char *main_src) {
    size_t count = 0;
    size_t i;
    objs[count++] = obj_of(main_src);
    for (i = 0; i < CORE_SRCS_COUNT; i++) objs[count++] = obj_of(core_srcs[i]);
    {
        size_t n;
        const char **host = target_srcs(&n);
        for (i = 0; i < n; i++) objs[count++] = obj_of(host[i]);
    }
    return count;
}

/* needs_link -- is bin missing or older than any object linked into it?
 * Called only after compile_objs() has flushed, so the objects' mtimes
 * are final by the time we look at them. */
static bool needs_link(const char *bin, const char *main_src) {
    const char *objs[CORE_SRCS_COUNT + MAX_HOST_SRCS + 1];
    size_t count = host_objs(objs, main_src);
    return nob_needs_rebuild(bin, objs, count) != 0;
}

/* --- live step times --------------------------------------------------
 *
 * Steps run in parallel, so the running ones are kept at the bottom of the
 * terminal: a line appears there when its step starts, and moves up into the
 * log, with the time, when the step finishes:
 *
 *   CLANG    build/obj/modules_vlc.o                     412 ms
 *   CLANG    build/obj/modules_wayland.o                 388 ms
 *   CLANG    build/obj/lib_zstd.o
 *   CLANG    build/obj/modules_waybar.o
 *
 * Only the running lines are ever redrawn, so a slow step cannot scroll away
 * before its time is known. A step's output goes to a file and is printed
 * under its line, whole: written straight to the terminal it would land among
 * the running ones.
 *
 * Without a terminal (a pipe, CI, a console with no escape codes) only the
 * finished lines are printed. The times include the contention between
 * parallel steps; `nob -t` measures each one alone.
 */
#ifdef NOB89_IMPLEMENTATION
/* nob89 runs one command at a time and cannot capture its output, so only
 * `nob -t` shows times there. */
static bool start_step(Nob_Cmd *cmd, const char *what) {
    if (timing) return run_timed(cmd, what);
    return nob_cmd_run(cmd);
}
static bool finish_steps(void) { return true; }
static void redraw_steps(const char *above, bool show) {
    NOB_UNUSED(above);
    NOB_UNUSED(show);
}
#else
typedef struct {
    Nob_Proc proc;
    unsigned id; /* names its output files */
    double start;
    bool live; /* shown at the bottom while it runs */
    char label[sizeof(pending_echo)];
} Step;

static struct {
    Step *items;
    size_t count;
    size_t capacity;
} steps = { 0 };

/* steps_drawn -- how many running lines are on the terminal right now, the
 * cursor being on the row below them. */
static size_t steps_drawn = 0;

/* term_size -- the size of the terminal on stderr; false when stderr is not
 * a terminal that understands escape codes. */
static bool term_size(size_t *rows, size_t *cols) {
#ifdef _WIN32
    const DWORD vt_processing = 0x0004; /* absent from older SDK headers */
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD mode;

    if (!GetConsoleMode(err, &mode)) return false;
    if (!SetConsoleMode(err, mode | vt_processing)) return false;
    if (!GetConsoleScreenBufferInfo(err, &info)) return false;
    *rows = (size_t)(info.srWindow.Bottom - info.srWindow.Top + 1);
    *cols = (size_t)info.dwSize.X;
#else
    const char *term = getenv("TERM");
    struct winsize ws;

    if (term == NULL || strcmp(term, "dumb") == 0) return false;
    if (ioctl(2, TIOCGWINSZ, &ws) != 0) return false;
    *rows = ws.ws_row;
    *cols = ws.ws_col;
#endif
    return *rows > 0 && *cols > 0;
}

/* redraw_steps -- replace the running lines at the bottom with `above`, then
 * draw them again below it when `show` is set. One write, so the terminal
 * never shows a half-drawn state. */
static void redraw_steps(const char *above, bool show) {
    Nob_String_Builder sb = { 0 };
    size_t rows, cols, i;

    if (steps_drawn > 0)
        nob_sb_appendf(&sb, "\033[%uA\033[J", (unsigned)steps_drawn);
    nob_sb_append_cstr(&sb, above);
    steps_drawn = 0;

    /* the top row and the last column stay free: a line that scrolled or
     * wrapped could not be found again */
    show = show && term_size(&rows, &cols);
    for (i = 0; show && i < steps.count && steps_drawn + 1 < rows; i++) {
        if (!steps.items[i].live) continue;
        nob_sb_appendf(&sb, "%.*s\n", (int)cols - 1, steps.items[i].label);
        steps_drawn++;
    }

    if (sb.count > 0) fwrite(sb.items, 1, sb.count, stderr);
    nob_sb_free(sb);
}

/* step_file -- where a step's stdout ("out") or stderr ("err") is kept. */
static const char *step_file(unsigned id, const char *ext) {
    return nob_temp_sprintf(OBJ_DIR "/step%u.%s", id, ext);
}

/* take_step_file -- append one captured stream to `sb`, ending in a newline,
 * and delete its file. */
static void take_step_file(Nob_String_Builder *sb, const char *path) {
    size_t before = sb->count;
    nob_read_entire_file(path, sb);
    if (sb->count > before && sb->items[sb->count - 1] != '\n')
        nob_da_append(sb, '\n');
    remove(path);
}

/* finish_step -- move a step that has left `steps` up into the log, with its
 * time and its output. */
static void finish_step(const Step *step) {
    double ms = (now_secs() - step->start) * 1000.0;
    Nob_String_Builder sb = { 0 };

    nob_sb_appendf(&sb, "%-48s %6.0f ms\n", step->label, ms);
    take_step_file(&sb, step_file(step->id, "out"));
    take_step_file(&sb, step_file(step->id, "err"));
    nob_sb_append_null(&sb);
    redraw_steps(sb.items, true);
    nob_sb_free(sb);
}

/* reap_steps -- one look at every running step, finishing those that ended.
 * False when one of them failed. */
static bool reap_steps(void) {
    bool ok = true;
    size_t i = 0;
    while (i < steps.count) {
        /* only the first wait sleeps, so a pass costs 1 ms, not 1 per step */
        Step step = steps.items[i];
        int ret = nob__proc_wait_async(step.proc, i == 0 ? 1 : 0);
        if (ret == 0) {
            i++;
            continue;
        }
        if (ret < 0) ok = false;
        steps.count--;
        /* in order, so the lines still running do not trade places */
        memmove(&steps.items[i], &steps.items[i + 1],
                (steps.count - i) * sizeof(step));
        finish_step(&step);
    }
    return ok;
}

/* finish_steps -- wait for every running step. False when one failed. */
static bool finish_steps(void) {
    bool ok = true;
    while (steps.count > 0) {
        if (!reap_steps()) ok = false;
    }
    return ok;
}

/* cc_takes_color -- does $CC know -fdiagnostics-color? Asked for because a
 * compiler writing to a file turns its colors off. */
static bool cc_takes_color(void) {
    const char *base = nob_path_name(cc_prog());
    if (is_msvc() || getenv("NO_COLOR") != NULL) return false;
    return strstr(base, "gcc") != NULL || strstr(base, "clang") != NULL
           || cc_basename_is("zig") || cc_basename_is("cc");
}

/* start_step -- run one compile or link in the background, `what` being the
 * file it makes; waits first while every slot is taken. False when it could
 * not start or an earlier step failed, with no step left running. */
static bool start_step(Nob_Cmd *cmd, const char *what) {
    static unsigned next_id = 0;
    Nob_Procs procs = { 0 };
    Nob_Cmd_Opt opt = { 0 };
    Step step = { 0 };
    size_t rows, cols;
    bool tty = term_size(&rows, &cols);
    bool ok = true;

    if (timing) return run_timed(cmd, what);
    if (!mkdir_if_needed(OBJ_DIR)) return false;
    while (ok && steps.count > (size_t)nob_nprocs()) ok = reap_steps();
    if (!ok) {
        finish_steps();
        return false;
    }

    step.id = next_id++;
    opt.async = &procs;
    opt.stdout_path = step_file(step.id, "out");
    opt.stderr_path = step_file(step.id, "err");
    if (tty && cc_takes_color())
        nob_cmd_append(cmd, "-fdiagnostics-color=always");
    pending_echo[0] = '\0';
    park_echo = true;
    step.start = now_secs();
    ok = nob_cmd_run_opt(cmd, opt);
    park_echo = false;
    if (!ok) {
        finish_steps();
        return false;
    }
    step.proc = procs.items[0];
    nob_da_free(procs);

    /* `nob -v` parks nothing: it has printed the full command line */
    step.live = tty && pending_echo[0] != '\0';
    if (pending_echo[0] != '\0')
        strcpy(step.label, pending_echo);
    else
        snprintf(step.label, sizeof(step.label), "  %-8s %s", "TIME", what);
    nob_da_append(&steps, step);
    redraw_steps("", true);
    return true;
}
#endif

/* compile_objs -- one gcc -c per source, all started at once (start_step()
 * caps the batch), waited on together. */
static bool compile_objs(const char **srcs, size_t count) {
    Nob_Cmd cmd = { 0 };
    size_t i;
    if (!mkdir_if_needed(BUILD_DIR)) return false;
    if (!mkdir_if_needed(OBJ_DIR)) return false;
    for (i = 0; i < count; i++) {
        if (!needs_compile(srcs[i])) continue;
        actions++;
        append_common_flags_for(&cmd, srcs[i]);
        if (dep_flag())
            cmd_append_args(&cmd, dep_flag(), "-MF", dep_of(srcs[i]), NULL);
        if (is_msvc()) {
            /* /Fo takes its path glued on, no separate argument. The .o
             * name (rather than MSVC's usual .obj) is fine and keeps
             * obj_of()/clean() single-dialect. */
            cmd_append_args(&cmd, "/c", srcs[i],
                            nob_temp_sprintf("/Fo%s", obj_of(srcs[i])), NULL);
        } else {
            cmd_append_args(&cmd, "-c", srcs[i], "-o", obj_of(srcs[i]), NULL);
        }
        if (!start_step(&cmd, obj_of(srcs[i]))) return false;
    }
    return finish_steps();
}

static void append_lib_objs(Nob_Cmd *cmd) {
    size_t i, n;
    const char **host = target_srcs(&n);
    for (i = 0; i < CORE_SRCS_COUNT; i++)
        nob_cmd_append(cmd, obj_of(core_srcs[i]));
    for (i = 0; i < n; i++) nob_cmd_append(cmd, obj_of(host[i]));
}

/* Windows-only link libs -- the sources' POSIX branches (see lib/net.c's
 * #else) need nothing beyond libc, so on a Linux host we link plain.
 *
 * -lwininet: lib/net.c's WinInet calls.
 * -ladvapi32: lib/fonts.c's RegOpenKeyExA/RegEnumValueA (registry font check).
 * -lws2_32: the sockets lib/tls.c runs its own TLS over -- linked only where
 * that client is built (target_needs_own_tls), since nothing else opens one.
 * -lshell32: SystemParametersInfoA (lib/wallpaper.c) links via user32 in
 * most mingw setups, but shell32 covers the COM-ish helpers if that ever
 * grows; included now so a future addition doesn't need a second flag
 * change hunted down by a link error.
 */
static void append_common_libs(Nob_Cmd *cmd) {
    if (is_msvc()) {
        /* cl hands plain .lib arguments straight to the linker. */
        cmd_append_args(cmd, "wininet.lib", "advapi32.lib", "user32.lib",
                        "shell32.lib", NULL);
        if (target_needs_own_tls()) nob_cmd_append(cmd, "ws2_32.lib");
        return;
    }
    if (target_windows()) {
        cmd_append_args(cmd, "-lwininet", "-ladvapi32", "-luser32", "-lshell32",
                        NULL);
        if (target_needs_own_tls()) nob_cmd_append(cmd, "-lws2_32");
    }
}

/* link_runtime -- the runtime-module host, built in one compiler invocation.
 * Its object set differs from the static host only by a preprocessor
 * definition, so compiling source-to-binary avoids mixing incompatible objects
 * in build/obj while leaving the ordinary static build unchanged. POSIX only:
 * it dlopens what it compiles. */
static bool link_runtime(const char *bin) {
    Nob_Cmd cmd = { 0 };
    const char *inputs[CORE_SRCS_COUNT + POSIX_SRCS_COUNT + TLS_SRCS_COUNT + 2];
    size_t count = 0;
    size_t i;
    /* The host links what lib/tls.c calls into, the same as the single binary
     * does: with OSR_HAVE_BEARSSL defined, that unit has a TLS stack under it.
     */
    bool own_tls = target_needs_own_tls();

    if (own_tls && !gen_cacert()) return false;
    inputs[count++] = "osr.c";
    for (i = 0; i < CORE_SRCS_COUNT; i++) inputs[count++] = core_srcs[i];
    for (i = 0; i < POSIX_SRCS_COUNT; i++) inputs[count++] = posix_srcs[i];
    if (own_tls)
        for (i = 0; i < TLS_SRCS_COUNT; i++) inputs[count++] = tls_srcs[i];
    inputs[count++] = POSIX_RUNTIME_SRC;
    collect_deps();
    if (nob_needs_rebuild(bin, inputs, count) == 0
        && nob_needs_rebuild(bin, deps.items, deps.count) == 0)
        return true;

    actions++;
    append_common_flags(&cmd);
    /* -rdynamic exports the host's symbols for the dlopen'd modules to
     * resolve. lcc's driver does not know it and would hand it to ld as an
     * input file; -Wl-E is the same linker flag (-E) through lcc's loader
     * options (-Wl takes the flags with no comma: -Wl,arg is a lone token). */
    cmd_append_args(&cmd, "-DOSR_RUNTIME_MODULES=1",
                    is_lcc() ? "-Wl-E" : "-rdynamic", "-o", bin, "osr.c", NULL);
    for (i = 0; i < CORE_SRCS_COUNT; i++) nob_cmd_append(&cmd, core_srcs[i]);
    for (i = 0; i < POSIX_SRCS_COUNT; i++) nob_cmd_append(&cmd, posix_srcs[i]);
    if (own_tls)
        for (i = 0; i < TLS_SRCS_COUNT; i++) nob_cmd_append(&cmd, tls_srcs[i]);
    cmd_append_args(&cmd, POSIX_RUNTIME_SRC, "-ldl", NULL);
    return start_step(&cmd, bin) && finish_steps();
}

/* link_exe -- main_src's own object + every shared object. Only started: the
 * caller waits with finish_steps(), so one batch links in parallel too. */
static bool link_exe(const char *bin, const char *main_src) {
    Nob_Cmd cmd = { 0 };
    if (!needs_link(bin, main_src)) return true;
    actions++;
    append_common_flags(&cmd);
    if (is_msvc()) {
        nob_cmd_append(&cmd, nob_temp_sprintf("/Fe%s", bin));
    } else {
        cmd_append_args(&cmd, "-o", bin, NULL);
    }
    nob_cmd_append(&cmd, obj_of(main_src));
    append_lib_objs(&cmd);
    append_common_libs(&cmd);
    return start_step(&cmd, bin);
}

/* link_standalone -- one object and no lib objects: the unity-built tests,
 * which include their subject rather than linking it. The system link
 * libraries still go on, because a unity that includes a unit calling
 * RegCreateKeyEx needs them as much as the real binary does. */
static bool link_standalone(const char *bin, const char *main_src) {
    Nob_Cmd cmd = { 0 };
    const char *obj = obj_of(main_src);
    if (nob_needs_rebuild(bin, &obj, 1) == 0) return true;
    actions++;
    append_common_flags(&cmd);
    if (is_msvc()) {
        nob_cmd_append(&cmd, nob_temp_sprintf("/Fe%s", bin));
    } else {
        cmd_append_args(&cmd, "-o", bin, NULL);
    }
    nob_cmd_append(&cmd, obj);
    append_common_libs(&cmd);
    return start_step(&cmd, bin);
}

/* --- running the test binaries --------------------------------------------
 *
 * The binaries share nothing. Every sandbox is its own mkdtemp (test/
 * harness.c), the two shell integration tests use $$-suffixed temporaries,
 * and nothing writes into the checkout. So the suite was serial only for the
 * sake of readable output, and on a 24-thread box that readability cost
 * thirty seconds of processes taking turns to sleep: the run sat at ~10% of
 * one core because almost every test is a parent waiting on a forked sandbox.
 *
 * Output stays exactly as readable. Each test's stdout and stderr are
 * captured to build/test/<name>.log and .err.log, and a wave's logs are
 * printed, whole, in the order the tests are LISTED once that wave finishes
 * -- so the transcript reads like the serial one it replaces, and progress
 * still appears as the run goes rather than all at the end.
 *
 * WHAT DECIDES PASS/FAIL: the wave's aggregate exit status, which is what
 * nob_procs_flush returns. The logs are for the person reading them; nothing
 * here parses them for a verdict.
 *
 * Under nob89 (the C89 backend) anything handed to .async is run
 * synchronously and jobs_cap() is 1, so this is the serial runner again
 * rather than a second code path to keep in step.
 *
 * Tests read fixtures via a path relative to test/unit_c/, so that is still
 * the directory they run in; only the binaries and their logs live under
 * build/, hence the climb back up in every path below.
 */

/* test_jobs -- how many at once. 0 means one per hardware thread; `-j N`,
 * `--jobs N` and NOB_JOBS set it. */
static int test_jobs = 0;

static size_t jobs_cap(void) {
    int n = test_jobs;
#ifdef NOB89_IMPLEMENTATION
    /* The C89 backend has no nob_nprocs and runs every .async command
     * synchronously; one at a time is what it is going to do regardless. */
    if (n <= 0) n = 1;
#else
    if (n <= 0) n = nob_nprocs();
#endif
    if (n < 1) n = 1;
    return (size_t)n;
}

/* --- the readout ----------------------------------------------------------
 *
 * pytest's shape, for pytest's reason: one line per test binary, one
 * character per assertion, a running percentage, and every failure's detail
 * gathered at the END where it gets read instead of scrolled past.
 *
 *   detect_test      ................................ [  8%]
 *   fans_test        .......................          [ 11%]
 *   net_test         ........F.......                 [ 14%]
 *
 *   ==== FAILURES ====
 *   net_test
 *     FAIL progress: the readout gives the current size AND the total
 *
 *   ==== 1 failed, 1701 passed in 4.13s ====
 *
 * The dots come from the test binaries themselves -- only they know what an
 * assertion is (test/harness.c, test/c_test.h, asked for with OSR_TEST_DOTS).
 * This file lays them out, totals them, and decides what red means.
 *
 * `nob -v test` turns it off: the binaries narrate every assertion again,
 * which is the mode for WRITING an expectation rather than reading a result.
 */

#define TEST_NAME_COL 18 /* the narrowest the name column may be */
#define TEST_PCT_COL  8  /* room the trailing "[ NN%]" needs */

/* name_col -- where the dots start, measured from the longest name actually
 * in the run rather than picked. A fixed field silently overflows for the
 * names longer than it (gnome_modules_test is 18 characters), and an
 * overflowing field is a line one or two columns wider than its neighbours --
 * which shows up as the percentages not lining up. Computed once per run, so
 * adding a test with a longer name cannot reintroduce that. */
static int name_col = TEST_NAME_COL;

static void measure_name_col(const char *const *names, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        int want = (int)strlen(names[i]) + 3; /* 2 of indent, 1 of gap */
        if (want > name_col) name_col = want;
    }
}

/* readout_active -- the pool is drawing. nob's own per-command echo ("RUN
 * ../../build/test/x") is the build talking about itself, and in the middle
 * of a readout whose whole point is one line per test it is noise between the
 * lines. Silenced for the duration rather than removed: `-v` still wants it,
 * and so does every other subcommand. */
static bool readout_active = false;
static int tests_total = 0;
static int tests_done = 0;
static long asserts_pass = 0;
static long asserts_fail = 0;
static bool verbose_mode = false;
#define FAILED_MAX 64
static const char *failed_names[FAILED_MAX];
static int failed_count = 0;

#ifdef _WIN32
static int use_color(void) { return 0; }
#else
static int use_color(void) { return isatty(1) && getenv("NO_COLOR") == NULL; }
#endif
static const char *c_green(void) { return use_color() ? "\033[0;32m" : ""; }
static const char *c_red(void) { return use_color() ? "\033[0;31m" : ""; }
static const char *c_dim(void) { return use_color() ? "\033[2m" : ""; }
static const char *c_nc(void) { return use_color() ? "\033[0m" : ""; }

/* export_action_log -- point every test's action log (lib/common.h) at one
 * file under build/, so a suite run never appends to the machine's own. Must
 * run before the chdir: the path is made absolute from here. */
static void export_action_log(void) {
    static char var[4096];
    snprintf(var, sizeof(var), "OSR_ACTION_LOG=%s/" TEST_BIN_DIR "/actions.log",
             nob_get_current_dir_temp());
#ifdef _WIN32
    _putenv(var);
#else
    putenv(var);
#endif
}

/* export_readout_env -- the two knobs the test binaries read. Set once in this
 * process so every child inherits them; there is no per-command environment
 * in the subset of nob this file builds against, and no test needs a
 * different answer from any other. */
static void export_readout_env(void) {
    static char dots[] = "OSR_TEST_DOTS=1";
    static char color[] = "OSR_TEST_COLOR=1";
#ifdef _WIN32
    _putenv(dots);
    if (use_color()) _putenv(color);
#else
    putenv(dots);
    if (use_color()) putenv(color);
#endif
}

/* term_cols -- how wide the dots may run.
 *
 * The terminal is asked first and $COLUMNS is the fallback, not the other way
 * round: a shell keeps COLUMNS for itself unless it was explicitly exported
 * (zsh does not export it), so trusting it means assuming 80 on a terminal
 * that is not 80 -- and a readout that wraps at the wrong column is exactly
 * the thing this width is for. */
static int term_cols(void) {
    int n = 0;
#if !defined(_WIN32) && defined(TIOCGWINSZ)
    struct winsize ws;
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) n = (int)ws.ws_col;
#endif
    if (n <= 0) {
        const char *env = getenv("COLUMNS");
        n = env != NULL ? atoi(env) : 0;
    }
    if (n < 40) n = 80;
    if (n > 200) n = 200;
    return n;
}

/* Paths. `prefix` is how far the caller's working directory is from the
 * checkout root -- the unit tests run in test/unit_c, the shell ones at the
 * root -- because a captured log is named the same either way. */
static const char *test_bin_at(const char *prefix, const char *name) {
    return nob_temp_sprintf("%s" TEST_BIN_DIR "/%s%s", prefix, name, exe());
}
static const char *test_out_at(const char *prefix, const char *name) {
    return nob_temp_sprintf("%s" TEST_BIN_DIR "/%s.log", prefix, name);
}
/* stderr gets a file of its own: two opens of one path would each truncate
 * it and then write over each other from separate offsets. */
static const char *test_err_at(const char *prefix, const char *name) {
    return nob_temp_sprintf("%s" TEST_BIN_DIR "/%s.err.log", prefix, name);
}

static void note_failure(const char *name) {
    if (failed_count < FAILED_MAX)
        failed_names[failed_count++] = nob_temp_strdup(name);
}

/* print_file -- one captured stream, verbatim. */
static void print_file(const char *path) {
    Nob_String_Builder sb = { 0 };
    if (nob_file_exists(path) <= 0) return;
    if (!nob_read_entire_file(path, &sb)) return;
    if (sb.count > 0) fwrite(sb.items, 1, sb.count, stdout);
    fflush(stdout);
    nob_sb_free(sb);
}

/* put_marks -- the dots, wrapped to the terminal, continuation lines indented
 * under the first.
 *
 * Counted in MARKS, never in bytes, and coloured HERE rather than passed
 * through from the test: a coloured dot the test wrote is ten bytes of escape
 * around one column of width, so byte-counting wrapped after five dots and
 * cut the escape sequence in half while doing it. The captured stream is
 * therefore reduced to bare '.' and 'F' on the way in (render), and the
 * colour is put back on the way out, where one mark is one column by
 * construction. */
static void put_marks(const char *marks, size_t len, int avail) {
    size_t i;
    int col = 0;
    for (i = 0; i < len; i++) {
        if (col == avail) {
            printf("\n%*s", name_col, "");
            col = 0;
        }
        if (marks[i] == 'F')
            printf("%sF%s", c_red(), c_nc());
        else
            printf("%s.%s", c_green(), c_nc());
        col++;
    }
    while (col < avail) {
        putchar(' ');
        col++;
    }
}

/* render -- one finished test as its readout line.
 *
 * The captured stdout is dots followed by "@@ <passed> <failed>", the count
 * trailer test/harness.c writes. A binary that died before printing it (a
 * crash, a signal, or one that was never spawned) has no counts, and that is
 * reported as the failure it is rather than quietly totalling as zero.
 *
 * WHOSE FAILURE IT IS comes from that trailer and nothing else. The wave's
 * exit status is an aggregate over everything running at the time, so using
 * it here named every test that happened to share a wave with a failing one.
 */
static void render(const char *prefix, const char *name) {
    Nob_String_Builder sb = { 0 };
    const char *path = test_out_at(prefix, name);
    char marks[4096];
    size_t nmarks = 0;
    long pass = 0, fail = 0;
    int counted = 0;
    int avail = term_cols() - name_col - TEST_PCT_COL;

    if (avail < 10) avail = 10;
    if (nob_file_exists(path) > 0 && nob_read_entire_file(path, &sb)) {
        size_t i;
        /* Marks in, escapes out. A test writes its dots already coloured (it
         * has to: run one directly and the colour is the point), but those
         * escapes are bytes without width, and anything downstream that
         * counts columns has to see one character per assertion. */
        for (i = 0; i < sb.count; i++) {
            char ch = sb.items[i];
            if (ch == '\033') {
                i++;
                if (i < sb.count && sb.items[i] == '[') {
                    i++;
                    while (i < sb.count
                           && !(sb.items[i] >= '@' && sb.items[i] <= '~'))
                        i++;
                }
                continue;
            }
            if (ch == '@' && i + 1 < sb.count && sb.items[i + 1] == '@') {
                counted = sscanf(sb.items + i, "@@ %ld %ld", &pass, &fail) == 2;
                break;
            }
            if (ch != '.' && ch != 'F') continue;
            if (nmarks < sizeof(marks)) marks[nmarks++] = ch;
        }
    }

    tests_done++;
    asserts_pass += pass;
    asserts_fail += fail;
    if (!counted || fail > 0) note_failure(name);

    printf("  %s%-*s%s", c_dim(), name_col - 2, name, c_nc());
    if (!counted) {
        printf("%s%-*s%s", c_red(), avail, "(crashed)", c_nc());
    } else {
        put_marks(marks, nmarks, avail);
    }
    printf(" [%3d%%]\n",
           tests_total > 0 ? tests_done * 100 / tests_total : 100);
    fflush(stdout);
    nob_sb_free(sb);
}

/* run_test_wave -- names[from..to) at once, then their lines in list order. */
static bool run_test_wave(const char *const *names, size_t from, size_t to) {
    Nob_Procs procs = { 0 };
    Nob_Cmd cmd = { 0 };
    size_t i;
    bool ok;

    for (i = from; i < to; i++) {
        Nob_Cmd_Opt opt = { 0 };
        nob_cmd_append(&cmd, test_bin_at("../../", names[i]));
        opt.async = &procs;
        opt.max_procs = jobs_cap();
        opt.stdout_path = test_out_at("../../", names[i]);
        opt.stderr_path = test_err_at("../../", names[i]);
        if (!nob_cmd_run_opt(&cmd, opt)) {
            nob_procs_flush(&procs);
            return false;
        }
    }
    ok = nob_procs_flush(&procs);

    for (i = from; i < to; i++) {
        if (verbose_mode) {
            nob_log(NOB_INFO, "--- %s ---", names[i]);
            print_file(test_out_at("../../", names[i]));
            print_file(test_err_at("../../", names[i]));
        } else {
            render("../../", names[i]);
        }
    }
    return ok;
}

/* run_tests -- every binary in one list, jobs_cap() at a time. The caller is
 * already inside test/unit_c. */
static bool run_tests(const char *const *names, size_t count) {
    size_t wave = jobs_cap();
    size_t i;
    bool ok = true;

    for (i = 0; i < count; i += wave) {
        size_t to = i + wave < count ? i + wave : count;
        if (!run_test_wave(names, i, to)) ok = false;
    }
    return ok;
}

static bool build_tests(void) {
    const char *srcs[TEST_COUNT];
    const char *usrcs[UNITY_TEST_COUNT];
    const char *psrcs[POSIX_TEST_COUNT];
    size_t i;
    /* The test binaries link the same objects the program does, the vendored
     * TLS stack among them on a Windows target. */
    if (target_needs_own_tls() && !gen_cacert()) return false;
    for (i = 0; i < TEST_COUNT; i++)
        srcs[i] = nob_temp_sprintf("test/unit_c/%s.c", test_names[i]);
    if (!compile_objs(srcs, TEST_COUNT)) return false;
    if (!mkdir_if_needed(TEST_BIN_DIR)) return false;
    for (i = 0; i < TEST_COUNT; i++) {
        const char *bin =
            nob_temp_sprintf(TEST_BIN_DIR "/%s%s", test_names[i], exe());
        if (!link_exe(bin, srcs[i])) return false;
    }
    if (!finish_steps()) return false;

    for (i = 0; i < UNITY_TEST_COUNT; i++) {
        usrcs[i] = nob_temp_sprintf("test/unit_c/%s.c", unity_test_names[i]);
    }
    if (!compile_objs(usrcs, UNITY_TEST_COUNT)) return false;
    for (i = 0; i < UNITY_TEST_COUNT; i++) {
        const char *bin =
            nob_temp_sprintf(TEST_BIN_DIR "/%s%s", unity_test_names[i], exe());
        if (!link_standalone(bin, usrcs[i])) return false;
    }
    if (!finish_steps()) return false;

    if (!target_windows()) {
        for (i = 0; i < POSIX_TEST_COUNT; i++) {
            psrcs[i] =
                nob_temp_sprintf("test/unit_c/%s.c", posix_test_names[i]);
        }
        if (!compile_objs(psrcs, POSIX_TEST_COUNT)) return false;
        for (i = 0; i < POSIX_TEST_COUNT; i++) {
            const char *bin = nob_temp_sprintf(TEST_BIN_DIR "/%s%s",
                                               posix_test_names[i], exe());
            if (!link_standalone(bin, psrcs[i])) return false;
        }
    } else {
        NOB_UNUSED(psrcs);
    }
    return finish_steps();
}

/* run_script_test -- the two integration tests are shell, and know nothing
 * about dots: they pass or they do not. One mark each, so they take their
 * place in the same readout instead of printing underneath it. */
static bool run_script_test(const char *name, const char *script) {
    Nob_Cmd cmd = { 0 };
    Nob_Cmd_Opt opt = { 0 };
    bool ok;

    cmd_append_args(&cmd, "sh", script, NULL);
    if (verbose_mode) {
        nob_log(NOB_INFO, "--- %s ---", name);
        return nob_cmd_run(&cmd);
    }
    opt.stdout_path = test_out_at("", name);
    opt.stderr_path = test_err_at("", name);
    ok = nob_cmd_run_opt(&cmd, opt);

    tests_done++;
    if (ok)
        asserts_pass++;
    else {
        asserts_fail++;
        note_failure(name);
    }
    printf("  %s%-*s%s%s%c%s", c_dim(), name_col - 2, name, c_nc(),
           ok ? c_green() : c_red(), ok ? '.' : 'F', c_nc());
    printf("%*s [%3d%%]\n", term_cols() - name_col - TEST_PCT_COL - 1, "",
           tests_total > 0 ? tests_done * 100 / tests_total : 100);
    fflush(stdout);
    return ok;
}

static bool run_runtime_module_tests(void) {
    return run_script_test("runtime_modules", "test/runtime_modules.sh");
}

static bool run_nob_module_tests(void) {
    return run_script_test("nob_modules", "test/nob_modules.sh");
}

/* The released binary run from a directory with no checkout in it: it detects
 * the box and fetches its own tree (osr.c's provision_tree). A sandbox cannot
 * stand in for that -- the whole scenario IS the absence of a tree, and the
 * clone is a real git run -- so it is a script here rather than a unit test. */
static bool run_standalone_tree_tests(void) {
    return run_script_test("standalone_tree", "test/standalone_tree.sh");
}

/* report -- the FAILURES section and the one line that says how it went.
 *
 * Every failing test's stderr is printed in FULL: that stream carries the
 * label, the detail, and (for a whole-text comparison) the line that
 * differed. A readout that says only "3 failed" makes the reader go digging
 * for what a captured log already knows. */
static void report(double elapsed) {
    int i;

    if (failed_count > 0) {
        printf("\n  %s==== FAILURES ====%s\n", c_red(), c_nc());
        for (i = 0; i < failed_count; i++) {
            printf("\n  %s%s%s\n", c_red(), failed_names[i], c_nc());
            print_file(test_err_at("", failed_names[i]));
        }
    }
    printf("\n  %s==== ", failed_count == 0 ? c_green() : c_red());
    if (asserts_fail > 0) printf("%ld failed, ", asserts_fail);
    if (failed_count > 0 && asserts_fail == 0)
        printf("%d crashed, ", failed_count);
    printf("%ld passed in %.2fs ====%s\n", asserts_pass, elapsed, c_nc());
    fflush(stdout);
}

static bool run_all_tests(void) {
    bool ok = true;
    size_t i;
    double started;
    if (!build_tests()) return false;
    /* A cross build produced binaries this machine cannot exec (a PE on
     * Linux). Building them is still the point -- that is the compile check
     * for the target -- so stop here rather than fail on the first exec. */
    if (!target_runnable()) {
        nob_log(NOB_INFO,
                "cross build: test binaries built, not run (no %s host here)",
                target_windows() ? "Windows" : "POSIX");
        return true;
    }
    NOB_UNUSED(i);
    tests_total = (int)(TEST_COUNT + UNITY_TEST_COUNT)
                  + (target_windows() ? 0 : (int)POSIX_TEST_COUNT + 3);
    started = now_secs();
    if (!verbose_mode) {
        export_readout_env();
        readout_active = true;
    }
    export_action_log();
    failed_count = 0;
    asserts_pass = asserts_fail = 0;
    tests_done = 0;
    measure_name_col(test_names, TEST_COUNT);
    measure_name_col(unity_test_names, UNITY_TEST_COUNT);
    if (!target_windows()) {
        static const char *const scripts[] = { "nob_modules", "runtime_modules",
                                               "standalone_tree" };
        measure_name_col(posix_test_names, POSIX_TEST_COUNT);
        measure_name_col(scripts, 3);
    }

    /* One chdir for the whole pool rather than one per test: the children
     * inherit the working directory at spawn, and every path the runner
     * composes is already relative to it. */
    if (!nob_set_current_dir("test/unit_c")) return false;
    if (!run_tests(test_names, TEST_COUNT)) ok = false;
    if (!run_tests(unity_test_names, UNITY_TEST_COUNT)) ok = false;
    if (!target_windows() && !run_tests(posix_test_names, POSIX_TEST_COUNT))
        ok = false;
    if (!nob_set_current_dir("../..")) return false;

    /* The integration tests stay serial and stay last: they are scripts
     * that drive a real git clone and a real compiler, so they are neither
     * short nor quiet. */
    if (!target_windows()) {
        if (!run_nob_module_tests()) ok = false;
        if (!run_runtime_module_tests()) ok = false;
        if (!run_standalone_tree_tests()) ok = false;
    }
    readout_active = false;
    /* A test whose own trailer says it failed is a failed run even if the
     * wave it was in exited cleanly, and the other way round. */
    if (failed_count > 0) ok = false;
    if (!verbose_mode) report(now_secs() - started);
    return ok;
}

static void delete_if_exists(const char *path) {
    if (nob_file_exists(path) > 0) nob_delete_file(path);
}

/* delete_built -- everything compile_objs left behind for one source: the
 * object and, when the compiler wrote one, its dependency file. */
static void delete_built(const char *src) {
    delete_if_exists(obj_of(src));
    delete_if_exists(dep_of(src));
}

static bool clean(void) {
    size_t i;
    delete_if_exists(bin_path("osr"));
    delete_if_exists(bin_path("osr-runtime"));
    delete_built("osr.c");
    for (i = 0; i < CORE_SRCS_COUNT; i++) delete_built(core_srcs[i]);
    for (i = 0; i < POSIX_SRCS_COUNT; i++) delete_built(posix_srcs[i]);
    for (i = 0; i < WIN_SRCS_COUNT; i++) delete_built(win_srcs[i]);
    if (!find_modules()) return false;
    for (i = 0; i < all_module_count; i++) delete_built(all_modules[i]);
    delete_if_exists(MODULES_GEN);
    for (i = 0; i < TLS_SRCS_COUNT; i++) delete_built(tls_srcs[i]);
    delete_if_exists(CACERT_SRC);
    for (i = 0; i < TEST_COUNT; i++) {
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s%s", test_names[i], exe()));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.log", test_names[i]));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.err.log", test_names[i]));
        delete_built(nob_temp_sprintf("test/unit_c/%s.c", test_names[i]));
    }
    for (i = 0; i < UNITY_TEST_COUNT; i++) {
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s%s", unity_test_names[i], exe()));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.log", unity_test_names[i]));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.err.log", unity_test_names[i]));
        delete_built(nob_temp_sprintf("test/unit_c/%s.c", unity_test_names[i]));
    }
    for (i = 0; i < POSIX_TEST_COUNT; i++) {
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s%s", posix_test_names[i], exe()));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.log", posix_test_names[i]));
        delete_if_exists(
            nob_temp_sprintf(TEST_BIN_DIR "/%s.err.log", posix_test_names[i]));
        delete_built(nob_temp_sprintf("test/unit_c/%s.c", posix_test_names[i]));
    }
    /* the compiler bookkeeping goes too: with no objects left there is no
     * toolchain to record, and dropping the detection cache is what makes
     * `clean` the way to have a newly installed compiler noticed. */
    delete_if_exists(CC_DETECTED);
    delete_if_exists(CC_STAMP);
    delete_if_exists(CC_DEPS);
    delete_if_exists(CC_PROBE_DEP);
    delete_if_exists(CC_PROBE_SRC);
    delete_if_exists(CC_PROBE_OBJ);
    delete_if_exists(CC_PROBE_BIN);
    return true;
}

/* cc_toolchain_check -- objects belong to the compiler that produced them.
 * Nothing in the timestamp rules notices a change of compiler, so without
 * this a build that switches (CC=gcc after a default tcc build, or a
 * detection that now lands somewhere else) finds every object newer than
 * its source, skips straight to the link, and hands one toolchain's objects
 * to another's linker -- which fails, if you are lucky, with something as
 * opaque as "undefined reference to `__va_arg`".
 *
 * So the compiler that built the current objects is recorded next to them,
 * and a mismatch means a full rebuild. Failing to write the stamp is not
 * fatal: the cost is re-cleaning next run, not a wrong build.
 */
static bool cc_toolchain_check(void) {
    const char *current = cc();
    Nob_String_Builder sb = { 0 };
    bool same = false;

    if (nob_file_exists(CC_STAMP) > 0 && nob_read_entire_file(CC_STAMP, &sb)) {
        nob_sb_append_null(&sb);
        same = strcmp(sb.items, current) == 0;
    }
    nob_sb_free(sb);
    if (same) return true;

    /* The dep-flag probe answered for the old compiler, so its cache goes
     * with the objects -- unconditionally, because clean() below runs only
     * when there are objects to drop, and a build/ with no obj/ still holds
     * a cc.deps that would hand tcc gcc's -MMD ("invalid option"). */
    delete_if_exists(CC_DEPS);
    if (nob_file_exists(OBJ_DIR) > 0) {
        nob_log(NOB_INFO, "compiler is now %s -- rebuilding everything",
                current);
        if (!clean()) return false;
    }
    if (!mkdir_if_needed(BUILD_DIR)) return false;
    if (cc_autodetected)
        nob_write_entire_file(CC_DETECTED, current, strlen(current));
    nob_write_entire_file(CC_STAMP, current, strlen(current));
    return true;
}

/* build_all -- every shared object plus the two program objects compiled in
 * one parallel batch, then both binaries linked from them. */
/* build_all -- one binary, build/osr. Every object it needs compiled in one
 * parallel batch, then linked. */
static bool build_all(void) {
    const char *srcs[CORE_SRCS_COUNT + MAX_HOST_SRCS + 1];
    size_t count = 0;
    size_t i, n;
    const char **host;

    if (!cc_toolchain_check() || !load_modules()) return false;

    host = target_srcs(&n);
    srcs[count++] = "osr.c";
    for (i = 0; i < CORE_SRCS_COUNT; i++) srcs[count++] = core_srcs[i];
    for (i = 0; i < n; i++) srcs[count++] = host[i];

    /* The vendored units take seconds each and the rest a fraction of one:
     * started last, they would keep the whole build waiting for them. */
    for (i = n = 0; i < count; i++) {
        const char *src = srcs[i];
        if (!vendored_src(src)) continue;
        srcs[i] = srcs[n];
        srcs[n++] = src;
    }

    if (target_needs_own_tls() && !gen_cacert()) return false;
    if (!compile_objs(srcs, count)) return false;
    if (!link_exe(bin_path("osr"), "osr.c")) return false;
    return finish_steps();
}

static bool build_runtime(void) {
    if (target_windows()) {
        nob_log(NOB_ERROR,
                "runtime C modules are supported only by the POSIX build");
        return false;
    }
    if (!cc_toolchain_check() || !load_modules()) return false;
    return link_runtime(bin_path("osr-runtime"));
}

/* --- autoconf-style command echo -------------------------------------
 *
 * nob.h echoes every command it starts in full, and offers no knob for it
 * short of NOB_NO_ECHO, which silences its whole log. At this tree's size
 * the full lines are unreadable: forty compiler invocations differing in
 * one filename each, then a link line naming twenty-three objects.
 *
 * The vendored header stays untouched -- its log handler hook is the
 * override point. Every command echo is rewritten the way an autoconf
 * build with silent rules prints: the tool that ran, then the file it
 * produced, one line per output.
 *
 *   TCC      build/obj/lib_net.o
 *   TCC      build/obj/install.o
 *   LD       build/install
 *   RUN      ../../build/test/test_ini
 *
 * The tool tag is the compiler's own name rather than a fixed "CC", so a
 * run says which compiler the detection settled on without anyone having
 * to read back to the "compiler: ..." line: GCC, TCC, ZIG CC, CLANG, CL.
 * Linking says LD whatever drives it, since that is the step's name, and
 * anything that is neither a compile nor a link -- a test binary being
 * started -- says RUN.
 *
 * Little is actually dropped: the flags are identical for every command in
 * a run (append_common_flags is the only source of them), and an object's
 * name says which source produced it (obj_of). `nob -v` / `nob --verbose`
 * -- or NOB_VERBOSE=1 in the environment, for the `make` wrapper, which
 * forwards no arguments -- leaves nob.h's own full lines alone. Every log
 * record that is not a command echo is passed through either way.
 */

/* the exact format string nob.h logs a started command with (see
 * nob__cmd_start_process); matching on it is what tells a command echo
 * apart from every other record the handler is handed. */
#define CMD_ECHO_FMT "CMD: %s"

static bool is_verbose_flag(const char *arg) {
    return strcmp(arg, "-v") == 0 || strcmp(arg, "--verbose") == 0;
}

static bool is_time_flag(const char *arg) {
    return strcmp(arg, "-t") == 0 || strcmp(arg, "--time") == 0;
}

/* `-j N` / `--jobs N`, and the glued spellings `-jN` / `--jobs=N`. The count
 * caps how many test binaries run at once (run_tests above). */
static bool is_jobs_flag(const char *arg) {
    return strcmp(arg, "-j") == 0 || strcmp(arg, "--jobs") == 0;
}
/* jobs_value_of -- the count glued to the flag, or NULL when it is not one of
 * the glued spellings (so the next argv entry is the value). */
static const char *jobs_value_of(const char *arg) {
    if (strncmp(arg, "--jobs=", 7) == 0) return arg + 7;
    if (arg[0] == '-' && arg[1] == 'j' && arg[2] != '\0') return arg + 2;
    return NULL;
}
static bool is_any_jobs_flag(const char *arg) {
    return is_jobs_flag(arg) || jobs_value_of(arg) != NULL;
}

/* Cmd_Brief -- what one rendered command line boils down to: the tool that
 * ran it and the file it acted on. `name` points into the line the handler
 * was given, which outlives the printing of it. */
#define TAG_CAP 24
typedef struct {
    char tag[TAG_CAP];
    const char *name;
    size_t name_len;
} Cmd_Brief;

static bool tok_eq(const char *tok, size_t n, const char *s) {
    return n == strlen(s) && memcmp(tok, s, n) == 0;
}

static bool tok_ends_with(const char *tok, size_t n, const char *suffix) {
    size_t m = strlen(suffix);
    return n >= m && memcmp(tok + n - m, suffix, m) == 0;
}

static bool tok_starts_with(const char *tok, size_t n, const char *prefix) {
    size_t m = strlen(prefix);
    return n >= m && memcmp(tok, prefix, m) == 0;
}

/* tag_append -- one argument's basename, upper-cased, onto the tag being
 * built: "/usr/bin/gcc" -> "GCC", "cl.exe" -> "CL". Truncates rather than
 * overflowing; a cross-compiler with a triple in its name is long enough
 * to make that reachable, and a clipped tag still reads fine. */
static void tag_append(char *dst, size_t cap, const char *tok, size_t n) {
    const char *base = tok;
    size_t len = strlen(dst);
    size_t i;
    for (i = 0; i < n; i++) {
        if (tok[i] == '/' || tok[i] == '\\') base = tok + i + 1;
    }
    n -= (size_t)(base - tok);
    if (n > 4 && memcmp(base + n - 4, ".exe", 4) == 0) n -= 4;
    for (i = 0; i < n && len + 1 < cap; i++) {
        dst[len++] = (char)toupper((unsigned char)base[i]);
    }
    dst[len] = '\0';
}

/* tool_tag -- the compiler's name as it goes on the line. "zig cc" is two
 * arguments and one compiler, so a second word that is not a flag joins
 * the tag: ZIG CC. */
static void tool_tag(char *dst, size_t cap, const char *prog, size_t prog_len,
                     const char *sub, size_t sub_len) {
    dst[0] = '\0';
    tag_append(dst, cap, prog, prog_len);
    if (sub != NULL && sub_len > 0 && sub[0] != '-' && sub[0] != '/') {
        size_t len = strlen(dst);
        if (len + 1 < cap) {
            dst[len++] = ' ';
            dst[len] = '\0';
            tag_append(dst, cap, sub, sub_len);
        }
    }
}

/* brief_cmd -- reduce one rendered command line to a tag and a filename.
 *
 * The input is what nob_cmd_render() produced, so an argument containing a
 * space arrives wrapped in single quotes -- hence the quote handling in the
 * scanner; anything else splits on spaces.
 *
 * What the scan is after: the program (argv[0], whatever it looks like --
 * an absolute /usr/bin/gcc must not be mistaken for a flag), whether -c//c
 * makes this a compile, and where the output goes. cl glues that path onto
 * its flag (/Fobuild/obj/x.o), everything else takes it as the argument
 * after a bare -o. */
static void brief_cmd(const char *line, Cmd_Brief *out) {
    const char *prog = NULL;
    size_t prog_len = 0;
    const char *sub = NULL;
    size_t sub_len = 0;
    const char *path = NULL;
    size_t path_len = 0;
    const char *first_in = NULL;
    size_t first_in_len = 0;
    bool compiling = false;
    bool has_src = false;
    bool has_obj = false;
    bool want_path = false;
    size_t i = 0;
    size_t argi = 0;

    while (line[i] != '\0') {
        const char *tok;
        size_t n;
        char quote = '\0';

        while (line[i] == ' ') i++;
        if (line[i] == '\0') break;
        if (line[i] == '\'') {
            quote = '\'';
            i++;
        }
        tok = line + i;
        while (line[i] != '\0' && line[i] != (quote != '\0' ? quote : ' ')) i++;
        n = (size_t)(line + i - tok);
        if (quote != '\0' && line[i] == quote) i++;

        if (argi++ == 0) {
            prog = tok;
            prog_len = n;
            continue;
        }
        if (sub == NULL) {
            sub = tok;
            sub_len = n;
        }

        if (want_path) {
            path = tok;
            path_len = n;
            want_path = false;
            continue;
        }
        if (tok_eq(tok, n, "-c") || tok_eq(tok, n, "/c")) {
            compiling = true;
            continue;
        }
        if (tok_eq(tok, n, "-o")) {
            want_path = true;
            continue;
        }
        if (tok_starts_with(tok, n, "/Fo") || tok_starts_with(tok, n, "/Fe")) {
            path = tok + 3;
            path_len = n - 3;
            continue;
        }
        if (tok_ends_with(tok, n, ".c"))
            has_src = true;
        else if (tok_ends_with(tok, n, ".o") || tok_ends_with(tok, n, ".obj"))
            has_obj = true;
        else
            continue;
        if (first_in == NULL) {
            first_in = tok;
            first_in_len = n;
        }
    }

    if (path == NULL && !has_src && !has_obj) {
        /* neither compile nor link: a test binary being started. */
        strcpy(out->tag, "RUN");
        out->name = prog;
        out->name_len = prog_len;
        return;
    }
    if (compiling || (has_src && !has_obj)) {
        /* a plain compile, or the compile-and-link of the self-rebuild --
         * either way the compiler is what the line is about. */
        tool_tag(out->tag, TAG_CAP, prog, prog_len, sub, sub_len);
    } else {
        strcpy(out->tag, "LD");
    }
    out->name = path != NULL ? path : first_in;
    out->name_len = path != NULL ? path_len : first_in_len;
}

static void brief_log_handler(Nob_Log_Level level, const char *fmt,
                              va_list args) {
    /* While the readout is drawing, nob's own commentary on the pool is
     * redundant with it: the per-command echo names binaries the readout is
     * about to list, and "command exited with exit code 1" restates a failure
     * the readout reports in its own vocabulary, under FAILURES, with the
     * detail attached. A test that could not be spawned at all still shows up
     * -- render() has no counts for it and says "(crashed)". */
    if (readout_active && level == NOB_ERROR) return;
    if (level == NOB_INFO && strcmp(fmt, CMD_ECHO_FMT) == 0) {
        Cmd_Brief brief;
        if (readout_active) return;
        if (level < nob_minimal_log_level) return;
        brief_cmd(va_arg(args, const char *), &brief);
        /* no "[INFO]" here: these lines are the build's output, not
         * commentary on it, and the column they line up in is the point. */
        if (timing || park_echo) {
            /* park it: run_timed() and start_step() print this line
             * themselves, with the duration. */
            size_t n = brief.name_len;
            if (n > sizeof(pending_echo) - 16) n = sizeof(pending_echo) - 16;
            sprintf(pending_echo, "  %-8s %.*s", brief.tag, (int)n, brief.name);
            return;
        }
        fprintf(stderr, "  %-8s %.*s\n", brief.tag, (int)brief.name_len,
                brief.name);
        return;
    }
    redraw_steps("", false);
    nob_default_log_handler(level, fmt, args);
    redraw_steps("", true);
}

/* want_verbose -- read-only on argv: it still has to reach
 * NOB_GO_REBUILD_URSELF intact, so that a nob which re-execs itself after
 * rebuilding keeps the flag it was given. */
static bool want_verbose(int argc, char **argv) {
    const char *env = getenv("NOB_VERBOSE");
    int i;
    if (env != NULL && *env != '\0' && strcmp(env, "0") != 0) return true;
    for (i = 1; i < argc; i++) {
        if (is_verbose_flag(argv[i])) return true;
    }
    return false;
}

static bool want_timing(int argc, char **argv) {
    const char *env = getenv("NOB_TIME");
    int i;
    if (env != NULL && *env != '\0' && strcmp(env, "0") != 0) return true;
    for (i = 1; i < argc; i++) {
        if (is_time_flag(argv[i])) return true;
    }
    return false;
}

/* want_jobs -- how many test binaries may run at once. NOB_JOBS is the
 * environment form, for the `make` wrapper and for CI. 0 leaves the default
 * (one per hardware thread). */
static int want_jobs(int argc, char **argv) {
    const char *env = getenv("NOB_JOBS");
    int i;
    for (i = 1; i < argc; i++) {
        const char *glued = jobs_value_of(argv[i]);
        if (glued != NULL) return atoi(glued);
        if (is_jobs_flag(argv[i]) && i + 1 < argc) return atoi(argv[i + 1]);
    }
    if (env != NULL && *env != '\0') return atoi(env);
    return 0;
}

/* drop_verbose_flags -- compact argv so the subcommand parse in main() sees
 * subcommands only, and `nob -v test` (or `nob -t test`, `nob -j 8 test`)
 * works in either order. `-j` takes a value, so that value goes too. */
static int drop_verbose_flags(int argc, char **argv) {
    int i;
    int n = 0;
    bool drop_next = false;
    for (i = 0; i < argc; i++) {
        if (i > 0 && drop_next) {
            drop_next = false;
            continue;
        }
        if (i > 0 && (is_verbose_flag(argv[i]) || is_time_flag(argv[i])))
            continue;
        if (i > 0 && is_any_jobs_flag(argv[i])) {
            drop_next = is_jobs_flag(argv[i]); /* the separate-value spelling */
            continue;
        }
        argv[n++] = argv[i];
    }
    return n;
}

int main(int argc, char **argv) {
    const char *program;
    const char *subcommand;

    timing = want_timing(argc, argv);
    verbose_mode = want_verbose(argc, argv);
    test_jobs = want_jobs(argc, argv);
    /* Per-command timings are only meaningful one command at a time, and the
     * test pool is the one place this program runs several. */
    if (timing) test_jobs = 1;
    if (timing) atexit(&report_timed_total);
    if (!want_verbose(argc, argv)) nob_set_log_handler(&brief_log_handler);
    NOB_GO_REBUILD_URSELF(argc, argv);
    argc = drop_verbose_flags(argc, argv);
    check_cc_detection();

    program = nob_shift(argv, argc);
    NOB_UNUSED(program);
    subcommand = argc > 0 ? nob_shift(argv, argc) : NULL;

    if (subcommand == NULL || strcmp(subcommand, "all") == 0
        || strcmp(subcommand, "static") == 0) {
        if (!build_all()) return 1;
        if (actions == 0) nob_log(NOB_INFO, "everything up to date");
        return 0;
    }
    if (strcmp(subcommand, "runtime") == 0) {
        if (!build_runtime()) return 1;
        if (actions == 0) nob_log(NOB_INFO, "everything up to date");
        return 0;
    }
    if (strcmp(subcommand, "both") == 0) {
        if (!build_all() || !build_runtime()) return 1;
        if (actions == 0) nob_log(NOB_INFO, "everything up to date");
        return 0;
    }
    if (strcmp(subcommand, "test") == 0) {
        if (!build_all()) return 1;
        /* The runtime host is a POSIX output (it dlopens what it compiles), so
         * it is built here only where it exists -- and it is built at all
         * because test/runtime_modules.sh drives it. */
        if (!target_windows() && !build_runtime()) return 1;
        return run_all_tests() ? 0 : 1;
    }
    if (strcmp(subcommand, "clean") == 0) { return clean() ? 0 : 1; }

    nob_log(
        NOB_ERROR,
        "unknown subcommand '%s' (try: static, runtime, both, test, clean; -v for full command lines, -j N for test parallelism)",
        subcommand);
    return 1;
}
