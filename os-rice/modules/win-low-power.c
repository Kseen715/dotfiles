/* modules/win-low-power.c -- a power plan for a cool, quiet laptop: the CPU
 * stays at its base clock, where it takes far less power than boosted, and
 * speeds up less eagerly.
 *
 * The cost is peak speed, most of all in a single thread. The plan is a copy
 * of Balanced, which is left as it was: `powercfg /setactive SCHEME_BALANCED`
 * goes back to it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-low-power", win_low_power, OSR_WINDOWS, NOT_THEMABLE)
/* 10240 is the first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

/* A GUID of our own, so a rerun finds the plan it made. */
#define PLAN "6f73722d-7269-4365-8c6f-6f6c706c616e"

/* Each row is a setting, then its value plugged in and on battery: boost off;
 * the energy preference, 0 for speed to 100 for saving; and the fan before
 * throttling (1), or on battery throttling before the fan (0). */
static const char *const low_power_plan[] = {
    "$bad=0;$g='" PLAN "';",
    "if(-not(powercfg /list|Out-String).Contains($g)){",
    "powercfg /duplicatescheme 381b4222-f694-41f0-9685-ff5bb260df2e $g|",
    "Out-Null};",
    "powercfg /changename $g 'Low power';",
    "foreach($r in 'PERFBOOSTMODE 0 0','PERFEPP 50 70','SYSCOOLPOL 1 0'){",
    "$n,$ac,$dc=$r.Split(' ');",
    "powercfg /setacvalueindex $g SUB_PROCESSOR $n $ac;",
    "if($LASTEXITCODE){$bad=1};",
    "powercfg /setdcvalueindex $g SUB_PROCESSOR $n $dc;",
    "if($LASTEXITCODE){$bad=1}};",
    "powercfg /setactive $g;if($LASTEXITCODE){$bad=1};exit $bad",
    NULL
};

#ifdef _WIN32

int osrm_win_low_power(void) {
    Str script;
    int ok;

    if (osr_theme_only()) return osr_theme_only_skip("win-low-power");

    str_init(&script);
    str_addlines(&script, low_power_plan);
    ok =
        osr_wintweak_run_ps("setting up the Low power plan", str_text(&script));
    str_free(&script);
    return ok;
}

#else /* !_WIN32 */

/* For the unit test, which includes this file for its script. */
int osrm_win_low_power(void) { return 0; }

#endif /* _WIN32 */
