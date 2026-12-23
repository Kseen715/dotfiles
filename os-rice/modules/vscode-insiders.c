/* modules/vscode-insiders.c -- VS Code Insiders + coding fonts: from the AUR
 * on Arch, else from Microsoft's repository (lib/build_vendor.c). Only Arch
 * packages the patched fonts; elsewhere they come from their release.
 *
 * POSIX, C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/fonts.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("vscode-insiders", vscode_insiders, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_FAIL)

/* release_fonts -- the same fonts from the Nerd Fonts release. */
static int release_fonts(void *ctx) {
    (void)ctx;
    (void)osr_install_nerd_font("CascadiaCode");
    (void)osr_install_nerd_font("CascadiaMono");
    return osr_install_nerd_font("IosevkaTerm");
}

int osrm_vscode_insiders(void) {
    static const char *const pkgs[] = { "vscode-insiders", NULL };
    static const char *const fonts[] = { "ttf-cascadia-code-nerd",
                                         "ttf-cascadia-mono-nerd",
                                         "ttf-iosevkaterm-nerd", NULL };
    int ok;

    ok = osr_pkg_install_step("Installing VS Code Insiders", pkgs);
    if (strcmp(osr_mod_pkg(), "pacman") == 0)
        return osr_pkg_install_step("Installing coding fonts", fonts) && ok;
    return osr_step("Installing coding fonts", release_fonts, NULL) && ok;
}
