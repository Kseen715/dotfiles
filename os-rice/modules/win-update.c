/* modules/win-update.c -- trigger a Windows Update run on demand: the other
 * half of modules/win-tweaks.c's wuauserv row, which sets Windows Update to
 * Manual so nothing installs behind your back.
 *
 * Both interfaces are issued. `wuauclt /detectnow` + `/updatenow` drive
 * Windows 7 (a reach target, PLAN_UNIVERSAL.md); on 10/11 wuauclt still
 * exits 0 but does nothing, and the Update Orchestrator (usoclient.exe) is
 * the real trigger. Whichever is not the live interface is a no-op there.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/elevate.h"
#include "../lib/ui.h"

#include <stddef.h>

#ifdef _WIN32

/* try_step -- run one trigger, reporting a non-zero exit as a warning
 * rather than a failure: one of the two interfaces being absent or inert is
 * the normal case. */
static void try_step(const char *desc, const char *cmd) {
    if (osr_run_step_cmd(desc, cmd) != 0) {
        osr_warnf("win-update: '%s' did not report success (may not be this "
                  "Windows version's interface)",
                  cmd);
    }
}

int osrm_win_update(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-update");

    /* One prompt, before any trigger: both drive a machine-wide service. */
    osr_elevate_now("installing Windows updates is a machine-wide change.");

    try_step("windows update: scan (wuauclt)", "wuauclt /detectnow");
    try_step("windows update: install (wuauclt)", "wuauclt /updatenow");

    /* Three verbs, in this order: each only queues work for the next. */
    if (osr_have_cmd("usoclient")) {
        try_step("windows update: scan (usoclient)", "usoclient StartScan");
        try_step("windows update: download (usoclient)",
                 "usoclient StartDownload");
        try_step("windows update: install (usoclient)",
                 "usoclient StartInstall");
    }

    /* No claim that anything was installed: every interface here hands work
     * to a service and returns long before that service is done. */
    osr_successf("win-update: update run requested -- Windows Update continues "
                 "in the background");
    return 1;
}

#else /* !_WIN32 */

/* Nothing to ask: there is no Windows Update here. */
int osrm_win_update(void) { return 0; }

#endif /* _WIN32 */
