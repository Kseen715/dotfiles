/* modules/curseforge.c -- CurseForge (AUR). CurseForge's PKGBUILD ships broken
 * checksums, so it needs helper flags the generic aur: provider doesn't carry
 * (--nosign + makepkg --skipchecksums): hence a direct helper call rather
 * than a pacman.map aur: row. Available module.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("curseforge", curseforge, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "pacman", NEED_FAIL)
OSR_NEED("module", "==", "paru", NEED_FAIL)

int osrm_curseforge(void) {
    const char *helper;
    char *argv[10];

    if (osr_pkg_native_installed("curseforge")) {
        osr_info_installed("curseforge", NULL);
        return 1;
    }
    helper = osr_pkg_aur_helper();
    if (*helper == '\0')
        osr_die("no AUR helper (paru/yay) - install 'paru' before curseforge");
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
