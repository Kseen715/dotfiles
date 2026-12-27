/* modules/win-remove-nahimic.c -- turn off Nahimic, the audio effects MSI and
 * others preinstall. The driver stays: sound works, without the effects.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

OSR_MODULE("win-remove-nahimic", win_remove_nahimic, OSR_WINDOWS, NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-nahimic", win_restore_nahimic, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

int osrm_win_remove_nahimic(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-nahimic");
    return osr_wintweak_disable_service("NahimicService",
                                        "vendor audio effects");
}

int osrm_win_restore_nahimic(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-restore-nahimic");
    return osr_wintweak_enable_service("NahimicService",
                                       "vendor audio effects");
}
