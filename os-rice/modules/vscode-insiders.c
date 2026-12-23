/* modules/vscode-insiders.c -- VS Code Insiders (AUR) + coding fonts. POSIX,
 * C89. Maps vscode-insiders -> aur:visual-studio-code-insiders-bin.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("vscode-insiders", vscode_insiders, OSR_POSIX, NOT_THEMABLE)

int osrm_vscode_insiders(void) {
    static const char *const pkgs[] = { "vscode-insiders", NULL };
    static const char *const fonts[] = { "ttf-cascadia-code-nerd",
                                         "ttf-cascadia-mono-nerd",
                                         "ttf-iosevkaterm-nerd", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing VS Code Insiders (AUR)", pkgs);
    return osr_pkg_install_step("Installing coding fonts", fonts) && ok;
}
