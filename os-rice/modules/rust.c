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
 * there, rustup is not run again.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/fetch.h"

#include <stddef.h>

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

/* user_x -- `test -x <path>` as the riced account, whose home root cannot
 * assume it can see. */
static int user_x(const char *path) {
    char *argv[4];
    argv[0] = (char *)"test";
    argv[1] = (char *)"-x";
    argv[2] = (char *)path;
    argv[3] = NULL;
    return osr_run_user(argv) == 0;
}

/* install_binstall -- cargo-binstall from its release script, then
 * cargo-update through it (through `cargo install` without it), each unless
 * already in ~/.cargo/bin. Best-effort: a failure warns. */
static void install_binstall(void) {
    Str bin, binstall, update, cargo;
    char *argv[5];

    str_initv(&bin, &binstall, &update, &cargo, (Str *)NULL);
    str_addzz(&bin, osr_mod_home(), "/.cargo/bin", (const char *)NULL);
    str_addzz(&binstall, str_text(&bin), "/cargo-binstall", (const char *)NULL);
    str_addzz(&update, str_text(&bin), "/cargo-install-update",
              (const char *)NULL);
    str_addzz(&cargo, str_text(&bin), "/cargo", (const char *)NULL);

    if (!user_x(str_text(&binstall))) {
        argv[0] = (char *)"bash";
        argv[1] = NULL;
        if (!osr_fetch_pipe_user(
                "https://raw.githubusercontent.com/cargo-bins/"
                "cargo-binstall/main/install-from-binstall-release.sh",
                argv))
            osr_warn(
                "cargo-binstall install failed - cargo: packages will build from source");
    }
    if (!user_x(str_text(&update))) {
        if (user_x(str_text(&binstall))) {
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
    str_freev(&bin, &binstall, &update, &cargo, (Str *)NULL);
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
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    if (user_x(str_text(&cargo))) {
        osr_infof("Rust already installed (%s) - skipping", str_text(&cargo));
    } else {
        ok = osr_step("Installing Rust via rustup", install_rustup, NULL) && ok;
    }
    str_free(&cargo);
    return osr_step("Installing cargo-binstall + cargo-update",
                    install_cargo_tooling, NULL)
           && ok;
}
