/* modules/win-remove-hibernation.c -- turn hibernation off, which deletes
 * hiberfil.sys (some 40% of RAM) and ends Fast Startup with it. A laptop left
 * asleep then loses its session when the battery runs out.
 *
 * win-restore-hibernation brings it back.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/ui.h"

OSR_MODULE("win-remove-hibernation", win_remove_hibernation, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-hibernation", win_restore_hibernation, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

int osrm_win_remove_hibernation(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-hibernation");
    return osr_run_step_cmd("turning hibernation off",
                            "powercfg /hibernate off")
           == 0;
}

int osrm_win_restore_hibernation(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-restore-hibernation");
    return osr_run_step_cmd("turning hibernation on", "powercfg /hibernate on")
           == 0;
}
