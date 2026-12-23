/* modules/steam.c -- Steam (native, from the [multilib] repo, which
 * the pacman-multilib module enables), the Wayland-scaling env var in the
 * user's .bashrc and, when systemd-resolved is in use, the resolv.conf stub
 * symlink Steam expects.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <sys/stat.h>

OSR_MODULE("steam", steam, OSR_POSIX, NOT_THEMABLE)
/* Skipped where the manager is not pacman. */
OSR_NEED("module", "==", "pacman-multilib", NEED_FAIL)

int osrm_steam(void) {
    static const char *const pkgs[] = { "steam", "ttf-liberation",
                                        "lib32-systemd", NULL };
    Str path;
    char *argv[5];
    int ok;
    struct stat st;

    ok = osr_pkg_install_step("Installing Steam", pkgs);

    str_init(&path);
    str_addzz(&path, osr_mod_home(), "/.bashrc", (const char *)NULL);
    ok = osr_ensure_line(str_text(&path),
                         "export STEAM_FORCE_DESKTOPUI_SCALING=1")
         && ok;
    str_setz(&path, osr_mod_home(), "/.local/share/Steam", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&path)) && ok;
    str_free(&path);

    /* Steam resolves names through its own bundled libc, which cannot follow a
     * plain /etc/resolv.conf on a systemd-resolved box: point it at the stub.
     */
    if (dir_exists("/run/systemd/resolve")
        && !(lstat("/etc/resolv.conf", &st) == 0 && S_ISLNK(st.st_mode))) {
        argv[0] = (char *)"ln";
        argv[1] = (char *)"-sf";
        argv[2] = (char *)"../run/systemd/resolve/stub-resolv.conf";
        argv[3] = (char *)"/etc/resolv.conf";
        argv[4] = NULL;
        (void)osr_run_root(argv);
    }
    return ok;
}
