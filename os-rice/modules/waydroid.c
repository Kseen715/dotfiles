/* modules/waydroid.c -- Waydroid (Android in a container) + GApps image + the
 * ARM translation layer for the detected CPU. POSIX, C89. Needs a real kernel
 * (binder), systemd, and network -> validated on hardware, not CI (§9).
 * Available module (not in the default rice.list).
 *
 * waydroid_script installs the ARM translation layer: upstream ships no
 * package, and the libs it fetches are per-vendor.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/git.h"
#include "../lib/needs.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("waydroid", waydroid, OSR_POSIX, NOT_THEMABLE)
/* Three names for one driver: the C binder, its out-of-tree module and the Rust
 * one, which is the only one Arch's kernel builds now. */
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_FAIL)
OSR_NEED("kmod", "==", "binder|binder_linux|rust_binder", NEED_FAIL)
OSR_NEED("init", "==", "systemd", NEED_FAIL)
OSR_NEED("session", "==", "wayland", NEED_HINT)

/* setup_venv -- a fresh venv at <src>/venv with waydroid_script's
 * requirements in it. Returns 1 on success. */
static int setup_venv(const char *src) {
    Str venv, pip, req;
    char *argv[6];
    int ok;

    str_initv(&venv, &pip, &req, (Str *)NULL);
    str_addzz(&venv, src, "/venv", (const char *)NULL);
    str_addzz(&pip, str_text(&venv), "/bin/pip", (const char *)NULL);
    str_addzz(&req, src, "/requirements.txt", (const char *)NULL);

    /* --clear: a venv left over from a failed run has whatever half-resolved
     * dependency set killed it. */
    argv[0] = (char *)"python3";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"venv";
    argv[3] = (char *)"--clear";
    argv[4] = venv.p;
    argv[5] = NULL;
    ok = osr_run_step_user("Setting up waydroid_script venv", argv);
    argv[0] = pip.p;
    argv[1] = (char *)"install";
    argv[2] = (char *)"-r";
    argv[3] = req.p;
    argv[4] = NULL;
    ok = osr_run_step_user("Installing waydroid_script deps", argv) && ok;

    str_freev(&venv, &pip, &req, (Str *)NULL);
    return ok;
}

/* install_arm_layer -- run waydroid_script for this CPU vendor: libhoudini on
 * Intel, libndk on AMD. Another vendor is warned about and returns 1. */
static int install_arm_layer(const char *src) {
    const char *vendor = env_str("OSR_CPU_VENDOR", "");
    const char *desc;
    Str py, main;
    char *argv[5];
    int ok;

    if (osr_need_met("cpu", "==", "intel")) {
        argv[3] = (char *)"libhoudini";
        desc = "Installing libhoudini (Intel)";
    } else if (osr_need_met("cpu", "==", "amd")) {
        argv[3] = (char *)"libndk";
        desc = "Installing libndk (AMD)";
    } else {
        osr_warnf(
            "unsupported CPU vendor '%s' for Waydroid ARM libs - skipping",
            vendor);
        return 1;
    }

    str_initv(&py, &main, (Str *)NULL);
    str_addzz(&py, src, "/venv/bin/python", (const char *)NULL);
    str_addzz(&main, src, "/main.py", (const char *)NULL);
    argv[0] = py.p;
    argv[1] = main.p;
    argv[2] = (char *)"install";
    argv[4] = NULL;
    /* It writes the overlay under /var/lib/waydroid and refuses anyone
     * but root. */
    ok = osr_run_step_root(desc, argv);
    str_freev(&py, &main, (Str *)NULL);
    return ok;
}

int osrm_waydroid(void) {
    /* lzip and venv are waydroid_script's. */
    static const char *const pkgs[] = { "waydroid", "waydroid-image-gapps",
                                        "lzip", "python-venv", NULL };
    char *init[] = { (char *)"waydroid", (char *)"init", (char *)"-s",
                     (char *)"GAPPS", NULL };
    char *shallow[] = { (char *)"--depth", (char *)"1", NULL };
    Str src;
    int ok;

    ok = osr_pkg_install_step("Installing Waydroid", pkgs);
    ok = osr_run_step_root("Initializing Waydroid (GApps)", init) && ok;

    str_init(&src);
    str_addzz(&src, osr_mod_home(), "/.cache/os-rice/waydroid_script",
              (const char *)NULL);
    ok = osr_git_repo("waydroid_script",
                      "https://github.com/casualsnek/waydroid_script.git",
                      str_text(&src), shallow)
         && ok;
    ok = setup_venv(str_text(&src)) && ok;
    ok = install_arm_layer(str_text(&src)) && ok;
    str_free(&src);

    return osr_service_enable("waydroid-container") && ok;
}
