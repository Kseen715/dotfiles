/* modules/discord.c -- Discord.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

int osrm_discord(void) {
    static const char *const pkgs[] = { "discord", NULL };
    return osr_pkg_install_step("Installing Discord", pkgs);
}
