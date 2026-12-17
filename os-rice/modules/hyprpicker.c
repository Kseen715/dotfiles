/* modules/hyprpicker.c -- hyprpicker color picker. Native on Arch, no config.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_hyprpicker(void) {
    static const char *const pkgs[] = { "hyprpicker", NULL };
    return osr_pkg_install_step("Installing hyprpicker", pkgs);
}
