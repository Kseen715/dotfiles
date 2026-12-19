/* modules/rust.c -- the Rust toolchain via rustup. Distro-agnostic: the
 * compiler and curl come from the package install (`build` maps per distro
 * through pkgmap), and rustup itself installs into OSR_USER's ~/.cargo as a
 * user-space toolchain. All user work runs AS that account, never as root
 * followed by a chown (§8).
 *
 * A prerequisite module: list it in a rice BEFORE any cargo: row (manifest
 * order is the dependency graph, §4). ~/.cargo/bin is added to PATH by the
 * dotfiles 00-env.zsh layer (§5); this module does not touch PATH.
 *
 * cargo-binstall + cargo-update turn every later cargo: row into a
 * prebuilt-binary download instead of a source build. binstall comes from its
 * own release script (a source build of it would defeat the point), and
 * cargo-update then rides binstall. Best-effort: plain `cargo install` still
 * works without them, so a failure warns. That step runs on every pass: it is
 * internally idempotent.
 *
 * Idempotency probe (§2): rustup drops cargo at ~/.cargo/bin; when it is
 * there, a rerun updates the stable toolchain instead of reinstalling.
 *
 * Windows: rustup's default host there is MSVC, which links with Visual
 * Studio's C++ build tools and the Windows SDK, so those come first, the way
 * rustup's book (installation/windows-msvc) installs them with winget.
 * rustup is the windows.map row (winget's Rustlang.Rustup runs rustup-init
 * -y, stable). cargo-binstall comes from its PowerShell release script; the
 * cargo-binstall-shim is not installed, since what calls it is a zsh alias.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#ifdef _WIN32
#include "../lib/build.h"
#include "../lib/ui.h"
#else
#include "../lib/fetch.h"
#endif

#include <stddef.h>
#include <string.h>

#define BINSTALL_URL                                                    \
    "https://raw.githubusercontent.com/cargo-bins/cargo-binstall/main/" \
    "install-from-binstall-release"

#ifdef _WIN32
#define EXE ".exe"
#else
#define EXE ""
#endif

/* cargo_bin -- <home>/.cargo/bin/<name> with this system's executable suffix,
 * into out (reset first). */
static void cargo_bin(Str *out, const char *name) {
    str_reset(out);
    str_addzz(out, osr_mod_home(), "/.cargo/bin/", name, EXE,
              (const char *)NULL);
}

/* have_tool -- 1 when path is a program the riced account can run: `test -x`
 * as that account on POSIX, whose home root cannot assume it can see. */
static int have_tool(const char *path) {
#ifdef _WIN32
    return file_exists(path);
#else
    char *argv[4];
    argv[0] = (char *)"test";
    argv[1] = (char *)"-x";
    argv[2] = (char *)path;
    argv[3] = NULL;
    return osr_run_user(argv) == 0;
#endif
}

/* rustc_version -- the version word of `rustc --version` ("1.92.0") into out
 * (reset first); empty when rustc does not run. */
static void rustc_version(Str *out) {
    Str rustc, line;
    char *argv[3];
    const char *v, *end;

    str_initv(&rustc, &line, (Str *)NULL);
    str_reset(out);
    cargo_bin(&rustc, "rustc");
    argv[0] = rustc.p;
    argv[1] = (char *)"--version";
    argv[2] = NULL;
    if (osr_run_user_capture(argv, &line)) {
        v = strchr(str_text(&line), ' ');
        if (v != NULL) {
            v++;
            for (end = v;
                 *end != '\0' && *end != ' ' && *end != '\r' && *end != '\n';
                 end++) {}
            str_add(out, v, (size_t)(end - v));
        }
    }
    str_freev(&rustc, &line, (Str *)NULL);
}

/* run_rustup_update -- osr_step body: `rustup update stable` as OSR_USER. */
static int run_rustup_update(void *ctx) {
    Str rustup;
    char *argv[4];
    int rc;
    (void)ctx;

    str_init(&rustup);
    cargo_bin(&rustup, "rustup");
    argv[0] = rustup.p;
    argv[1] = (char *)"update";
    argv[2] = (char *)"stable";
    argv[3] = NULL;
    rc = osr_run_user(argv);
    str_free(&rustup);
    return rc == 0;
}

/* update_rust -- bring an installed toolchain to the current stable and say
 * which version that is. Best-effort: offline, the installed one stays. */
static void update_rust(void) {
    Str before, after;

    str_initv(&before, &after, (Str *)NULL);
    rustc_version(&before);
    if (osr_step_try("Updating Rust (rustup update stable)", run_rustup_update,
                     NULL)) {
        rustc_version(&after);
        if (strcmp(str_text(&before), str_text(&after)) == 0)
            osr_infof("rust %s is current", str_text(&after));
        else
            osr_successf("upgraded rust %s -> %s", str_text(&before),
                         str_text(&after));
    } else {
        osr_warnf("rustup update failed - keeping rust %s", str_text(&before));
    }
    str_freev(&before, &after, (Str *)NULL);
}

/* fetch_binstall -- cargo-binstall from its release script, this system's
 * flavour of it, as OSR_USER. 1 on success. */
static int fetch_binstall(void) {
#ifdef _WIN32
    return osr_run_install_script(BINSTALL_URL ".ps1", "cargo-binstall");
#else
    char *argv[2];
    argv[0] = (char *)"bash";
    argv[1] = NULL;
    return osr_fetch_pipe_user(BINSTALL_URL ".sh", argv);
#endif
}

/* install_binstall -- cargo-binstall from its release script, then
 * cargo-update through it (through `cargo install` without it), each unless
 * already in ~/.cargo/bin. Best-effort: a failure warns. */
static void install_binstall(void) {
    Str binstall, update, cargo;
    char *argv[5];

    str_initv(&binstall, &update, &cargo, (Str *)NULL);
    cargo_bin(&binstall, "cargo-binstall");
    cargo_bin(&update, "cargo-install-update");
    cargo_bin(&cargo, "cargo");

    if (!have_tool(str_text(&binstall)) && !fetch_binstall())
        osr_warn("cargo-binstall install failed - cargo: packages will build "
                 "from source");
    if (!have_tool(str_text(&update))) {
        if (have_tool(str_text(&binstall))) {
            argv[0] = binstall.p;
            argv[1] = (char *)"--no-confirm";
            argv[2] = (char *)"cargo-update";
            argv[3] = NULL;
        } else {
            argv[0] = cargo.p;
            argv[1] = (char *)"install";
            argv[2] = (char *)"--locked";
            argv[3] = (char *)"cargo-update";
            argv[4] = NULL;
        }
        if (osr_run_user(argv) != 0) osr_warn("cargo-update install failed");
    }
    str_freev(&binstall, &update, &cargo, (Str *)NULL);
}

#ifdef _WIN32

/* VS_WINGET -- rustup's book's command, plus --wait --passive --norestart:
 * --override replaces winget's own silent switches, and without --wait it
 * returns before the tools exist. */
#define VS_WINGET                                                           \
    "winget install --id Microsoft.VisualStudio.Community --source winget"  \
    " --force --accept-source-agreements --accept-package-agreements"       \
    " --override \"--add Microsoft.VisualStudio.Component.VC.Tools.x86.x64" \
    " --add Microsoft.VisualStudio.Component.VC.Tools.ARM64"                \
    " --add Microsoft.VisualStudio.Component.Windows11SDK.28000"            \
    " --addProductLang En-us --wait --passive --norestart\""

/* have_msvc -- 1 when vswhere, Visual Studio's own locator, finds an install
 * with this machine's MSVC compiler and linker. */
static int have_msvc(void) {
    const char *tools =
        strcmp(env_str("OSR_ARCH", ""), "arm64") == 0
            ? "Microsoft.VisualStudio.Component.VC.Tools.ARM64"
            : "Microsoft.VisualStudio.Component.VC.Tools.x86.x64";
    Str vswhere, out;
    char *argv[10];
    int found;

    str_initv(&vswhere, &out, (Str *)NULL);
    str_addzz(&vswhere, env_str("ProgramFiles(x86)", "C:\\Program Files (x86)"),
              "\\Microsoft Visual Studio\\Installer\\vswhere.exe",
              (const char *)NULL);
    argv[0] = vswhere.p;
    argv[1] = (char *)"-latest";
    argv[2] = (char *)"-products";
    argv[3] = (char *)"*";
    argv[4] = (char *)"-requires";
    argv[5] = (char *)tools;
    argv[6] = (char *)"-property";
    argv[7] = (char *)"installationPath";
    argv[8] = NULL;
    found = file_exists(str_text(&vswhere)) && osr_run_capture(argv, &out)
            && out.len > 0;
    str_freev(&vswhere, &out, (Str *)NULL);
    return found;
}

int osrm_rust(void) {
    static const char *const pkgs[] = { "rustup", NULL };
    Str rustup;
    int ok = 1;

    if (osr_theme_only()) return 1;

    /* The exit code is not the verdict: the installer's 3010 means "reboot
     * to finish", with the tools already in place. */
    if (have_msvc()) {
        osr_infof("MSVC build tools already installed - skipping");
    } else if (osr_run_step_cmd("Installing Visual Studio C++ build tools",
                                VS_WINGET)
                   != 0
               && !have_msvc()) {
        osr_warnf("rust: no MSVC build tools; rustc runs but cargo cannot "
                  "link (see rustup's book, installation/windows-msvc)");
        ok = 0;
    }

    /* By path, not PATH: rustup-init writes PATH for new sessions only. */
    str_init(&rustup);
    cargo_bin(&rustup, "rustup");
    if (have_tool(str_text(&rustup)))
        update_rust();
    else
        ok = osr_pkg_install_step("Installing Rust via rustup", pkgs) && ok;
    str_free(&rustup);

    install_binstall();
    return ok;
}

#else /* !_WIN32 */

/* install_rustup -- the upstream installer, piped into a shell as OSR_USER.
 * --no-modify-path: the shell layers own $PATH (§5), and rustup appending its
 * own line to .profile would be a second manager of the same thing. */
static int install_rustup(void *ctx) {
    char *argv[10];
    (void)ctx;
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-s";
    argv[2] = (char *)"--";
    argv[3] = (char *)"-y";
    argv[4] = (char *)"--default-toolchain";
    argv[5] = (char *)"stable";
    argv[6] = (char *)"--profile";
    argv[7] = (char *)"minimal";
    argv[8] = (char *)"--no-modify-path";
    argv[9] = NULL;
    if (!osr_fetch_pipe_user("https://sh.rustup.rs", argv))
        osr_die("rustup install failed");
    return 1;
}

/* install_cargo_tooling -- osr_step body: install_binstall, then the
 * cargo-binstall-shim. Fails only when the shim cannot be made executable. */
static int install_cargo_tooling(void *ctx) {
    Str shim_src, shim_dst;
    int ok;
    (void)ctx;

    install_binstall();

    /* The shim 20-aliases.zsh's cargo() hands to `cargo install-update -r`:
     * cargo-update invokes it as `<shim> install ...` and it rewrites that into
     * a binstall call. Dotfiles-owned (§5): a flag translation, not a
     * setting. */
    str_initv(&shim_src, &shim_dst, (Str *)NULL);
    str_addzz(&shim_src, osr_mod_dotfiles(), "/cargo/cargo-binstall-shim",
              (const char *)NULL);
    str_addzz(&shim_dst, osr_mod_home(), "/.local/bin/cargo-binstall-shim",
              (const char *)NULL);
    (void)osr_install_layer(str_text(&shim_src), str_text(&shim_dst));
    /* The step's verdict is this chmod's: an unexecutable shim is a cargo()
     * alias that silently does nothing, so it fails the step. */
    ok = osr_chmod("0755", str_text(&shim_dst), 0);

    str_freev(&shim_src, &shim_dst, (Str *)NULL);
    return ok;
}

int osrm_rust(void) {
    static const char *const deps[] = { "build", "curl", NULL };
    static const char *const native[] = { "build", "curl", "rust", NULL };
    Str cargo;
    int ok;

    /* No theme layer in a toolchain, and rustup and cargo are plain commands
     * theme-only does not neutralise. Guarded here, not in the module table,
     * because modules/serie.c calls this directly. */
    if (osr_theme_only()) return 1;

    /* Termux: rustup refuses to run (it compares $HOME against the euid
     * home, and an Android app uid has no passwd entry), and cargo-binstall's
     * *-unknown-linux-gnu asset cannot start on bionic. termux-main packages
     * the toolchain natively (see lib/pkgmap/termux.map). */
    if (osr_on_termux())
        return osr_pkg_install_step("Installing Rust (native package)", native);

    ok = osr_pkg_install_step("Installing build tools (cc, curl)", deps);

    str_init(&cargo);
    cargo_bin(&cargo, "cargo");
    if (have_tool(str_text(&cargo))) {
        update_rust();
    } else {
        ok = osr_step("Installing Rust via rustup", install_rustup, NULL) && ok;
    }
    str_free(&cargo);
    return osr_step("Installing cargo-binstall + cargo-update",
                    install_cargo_tooling, NULL)
           && ok;
}

#endif /* _WIN32 */
