/* modules/win-no-idle-sleep.c -- an idle PC only turns its screen off: it
 * neither sleeps nor hibernates by itself, plugged in or on battery.
 *
 * The lid, the power button and Start's Sleep still work, and so does what
 * Windows does at a critical battery level. When the screen goes off stays as
 * it is set. On a PC with Modern Standby (`powercfg /a` lists S0) the screen
 * going off is itself the way into standby, which this does not stop.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

OSR_MODULE("win-no-idle-sleep", win_no_idle_sleep, OSR_WINDOWS, NOT_THEMABLE)
/* 10240 is the first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

/* Every plan, so that switching plans does not bring sleep back. The GUID is
 * the unattended sleep timeout, for a PC that a timer or the network woke. */
#define NO_IDLE_SLEEP                                                    \
    "$bad=0;foreach($m in [regex]::Matches((powercfg /list|Out-String)," \
    "'[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}')){"                     \
    "foreach($s in 'STANDBYIDLE','HIBERNATEIDLE',"                       \
    "'7bc4a2f9-d8fc-4469-b07b-33eb785aaca0'){"                           \
    "foreach($v in '/setacvalueindex','/setdcvalueindex'){"              \
    "powercfg $v $m.Value SUB_SLEEP $s 0;if($LASTEXITCODE){$bad=1}}}};"  \
    "powercfg /setactive SCHEME_CURRENT;if($LASTEXITCODE){$bad=1};exit $bad"

#ifdef _WIN32

int osrm_win_no_idle_sleep(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-no-idle-sleep");
    return osr_wintweak_run_ps("turning off sleep on idle", NO_IDLE_SLEEP);
}

#else /* !_WIN32 */

/* For the unit test, which includes this file for its script. */
int osrm_win_no_idle_sleep(void) { return 0; }

#endif /* _WIN32 */
