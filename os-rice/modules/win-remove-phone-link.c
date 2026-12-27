/* modules/win-remove-phone-link.c -- remove Phone Link and Cross Device, the
 * phone integration.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-remove-phone-link", win_remove_phone_link, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-phone-link", win_restore_phone_link, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

static const osr_wintweak_app apps[] = {
    { "Microsoft.YourPhone", "9NMPJ99VJBWV" },
    { "MicrosoftWindows.CrossDevice", "9NTXGKQ8P7N0" },
    { NULL, NULL }
};

int osrm_win_remove_phone_link(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-phone-link");
    return osr_wintweak_remove_apps("removing Phone Link", apps);
}

int osrm_win_restore_phone_link(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-restore-phone-link");
    return osr_wintweak_restore_apps("installing Phone Link", apps);
}
