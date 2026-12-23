/* modules/curseforge.c -- CurseForge: the vendor's .deb on Debian, Ubuntu and
 * Fedora (lib/build_opt.c), the AUR on Arch. The AUR's PKGBUILD ships broken
 * checksums, so it needs helper flags the generic aur: provider doesn't carry
 * (--nosign + makepkg --skipchecksums): hence a direct helper call rather
 * than a pacman.map aur: row. Available module.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("curseforge", curseforge, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_FAIL)
OSR_NEED("arch", "==", "x86_64", NEED_FAIL)

int osrm_curseforge(void) {
    static const char *const pkgs[] = { "curseforge", NULL };
    static const char *const paru[] = { "paru", NULL };
    const char *helper;
    char *argv[10];

    if (strcmp(osr_mod_pkg(), "pacman") != 0)
        return osr_pkg_install_step("Installing CurseForge", pkgs);
    if (osr_pkg_native_installed("curseforge")) {
        osr_info_installed("curseforge", NULL);
        return 1;
    }
    if (*osr_pkg_aur_helper() == '\0')
        (void)osr_pkg_install_step("Bootstrapping paru (AUR helper)", paru);
    helper = osr_pkg_aur_helper();
    if (*helper == '\0') osr_die("no AUR helper (paru/yay) for curseforge");
    osr_warn(
        "skipping checksum verification for curseforge (upstream ships broken sums)");
    argv[0] = (char *)helper;
    argv[1] = (char *)"-S";
    argv[2] = (char *)"--needed";
    argv[3] = (char *)"--noconfirm";
    argv[4] = (char *)"--nosign";
    argv[5] = (char *)"curseforge";
    argv[6] = (char *)"--mflags";
    argv[7] = (char *)"--skipchecksums";
    argv[8] = NULL;
    return osr_run_step_user("Installing CurseForge (AUR)", argv);
}
