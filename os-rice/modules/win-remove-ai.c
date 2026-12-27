/* modules/win-remove-ai.c -- turn off the host of Windows' on-device AI
 * components. Features built on it (Recall, Click to Do, AI actions) may stop
 * working.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

OSR_MODULE("win-remove-ai", win_remove_ai, OSR_WINDOWS, NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-ai", win_restore_ai, OSR_WINDOWS, NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

int osrm_win_remove_ai(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-ai");
    return osr_wintweak_disable_service("WSAIFabricSvc",
                                        "host of the Windows AI components");
}

int osrm_win_restore_ai(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-restore-ai");
    return osr_wintweak_enable_service("WSAIFabricSvc",
                                       "host of the Windows AI components");
}
