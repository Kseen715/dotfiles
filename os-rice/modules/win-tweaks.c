/* modules/win-tweaks.c -- the OS debloat/tweak pass: telemetry, diagnostics,
 * search indexing, superfetch and Windows Update's start type, plus the
 * Explorer/taskbar/snap registry settings and the `sudo` switch.
 *
 * The policy is two tables, (setting, value) rows read top to bottom, each
 * with its rationale (what the service costs, what breaks if it is off).
 * lib/wintweak.h is the mechanism.
 *
 * Not win11-: every service row exists on Windows 7 or 10, as do
 * HideFileExt/Hidden/DontPrettyPath (XP-era), DisallowShaking (7) and
 * SnapAssist (10). Only the four snap-layout rows, TaskbarEndTask and sudo
 * are 11-only, and ShowCortanaButton is a 10 setting 11 no longer reads. Rows
 * apply unconditionally rather than on a detected version: a DWORD a build
 * does not read changes nothing, while a wrong version guess would skip a
 * setting silently.
 *
 * The win- prefix marks an OS-level pass over a Windows machine (no package,
 * no font, no config, no theme layer), not a standalone app module; see
 * modules/WINDOWS.md.
 *
 * Both tables build everywhere, so test/unit_c/wintweak_test.c asserts the
 * policy on any host.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/elevate.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-tweaks", win_tweaks, OSR_WINDOWS, NOT_THEMABLE)

/* ===========================================================================
 * the policy
 * ======================================================================== */

/* --- registry tweaks -------------------------------------------------------
 *
 * Where Windows' own default differs from the value written, the comment
 * says so: that default is the "restore it" value.
 *
 * enabled == 0 rows: DontPrettyPath is known but not applied. Kept, off,
 * rather than dropped: see the `enabled` field.
 */
#define ADVANCED \
    "HKCU:Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced"

static const osr_wintweak_reg g_reg_tweaks[] = {
    /* Explorer -- all three are XP-era settings every Windows since reads. */
    { ADVANCED, "HideFileExt", 0, 1,
      "show file extensions" }, /* Windows default: 1 */
    { ADVANCED, "Hidden", 1, 1, "show hidden files" },
    { ADVANCED, "DontPrettyPath", 1, 0,
      "keep the on-disk casing of paths in the address bar" },

    /* Taskbar */
    { ADVANCED, "ShowCortanaButton", 0, 1, /* Windows 10; 11 has no */
      "hide the Cortana button" },         /* such button. Default: 1 */
    { ADVANCED "\\TaskbarDeveloperSettings", "TaskbarEndTask", 1, 1,
      "End task in the taskbar right-click menu" }, /* Windows 11 22H2+ */
    { ADVANCED, "DisallowShaking", 1, 1,            /* Windows 7+ */
      "no aero-shake minimize (shaking a window stops hiding the rest)" },

    /* Multitasking / snap. Every one of these is off: Windows 11's snap
     * layer is the single most intrusive part of its window management,
     * and this whole group exists to get a plain tiling-friendly desktop
     * back. Windows' own default for each is 1.
     * SnapAssist goes back to Windows 10; the other four are 11's own
     * snap-layouts UI and are simply unread on 10. */
    { ADVANCED, "EnableTaskGroups", 0, 1, /* Windows 11 */
      "no alt-tab task groups" },
    { ADVANCED, "SnapAssist", 0, 1, /* Windows 10+ */
      "no snap assist" },
    { ADVANCED, "EnableSnapBar", 0, 1, /* Windows 11 */
      "no snap bar at the top of the screen" },
    { ADVANCED, "EnableSnapAssistFlyout", 0, 1, /* Windows 11 */
      "no snap assist flyout" },
    { ADVANCED, "DITest", 0, 1, /* Windows 11 */
      "no soft-bound snapping" },

    /* sudo -- Windows 11 24H2 and later only, and the one machine-wide row,
     * so the only reason this module needs Administrator for its registry
     * half at all. 3 is the "inline" mode (the elevated command runs in the
     * current window); 0 disables it, 1 is a new window, 2 is
     * input-disabled. On an older build this just creates a key nothing
     * reads. */
    { "HKLM:Software\\Microsoft\\Windows\\CurrentVersion\\Sudo", "Enabled", 3,
      1, "enable sudo, inline mode" }
};
#define REG_COUNT (sizeof(g_reg_tweaks) / sizeof(g_reg_tweaks[0]))

/* --- service tweaks --------------------------------------------------------
 *
 * Nothing in this table is Windows 11 specific: DiagTrack and
 * dmwappushservice arrived with 8.1/10, the other five go back to XP or
 * Vista, and a service a given edition does not ship is reported and
 * skipped.
 *
 *   DiagTrack (Connected User Experiences and Telemetry)
 *       Collects usage, app, performance and error data and sends it to
 *       Microsoft -- the main telemetry channel. Costs 50-150 MB RAM,
 *       5-10% CPU while uploading, and constant network traffic.
 *       Consequences of disabling: none. The system behaves identically.
 *
 *   DPS (Diagnostic Policy Service)
 *       Analyses Windows problems, runs diagnostic scripts, collects
 *       reports. 20-40 MB RAM, wakes on trouble. Consequences: the
 *       built-in troubleshooters stop working. Not a loss if you diagnose
 *       with third-party tools (HWiNFO, CrystalDiskInfo).
 *
 *   dmwappushservice (WAP Push Service)
 *       Carries Microsoft's push notifications -- in practice, the Start
 *       menu ads and Explorer "recommendations". 10-15 MB RAM, always
 *       resident. Consequences: those ads stop. That is the point.
 *
 *   WSearch (Windows Search)
 *       Indexes every file on every disk. 100-500 MB RAM and 30-50%
 *       sustained disk activity. Consequences: Explorer search becomes a
 *       live scan, so it is slower -- imperceptibly so on an SSD -- and
 *       the disk goes quiet.
 *
 *   SysMain (Superfetch)
 *       Preloads frequently used applications into RAM based on usage
 *       analysis. Useful in the HDD era, an anachronism now. 50-200 MB
 *       RAM plus continuous profiling. Consequences: none on an SSD; on an
 *       HDD, under half a second more to start an app.
 *
 *   Fax
 *       Fax support, 5-10 MB RAM. Consequences: none whatsoever. Kept with
 *       enabled == 0; see the `enabled` field on why an off row is kept
 *       rather than deleted.
 *
 *   wuauserv (Windows Update) -- deliberately NOT disabled
 *       A double-edged one. Turning updates off entirely leaves the
 *       machine unpatched; leaving them automatic means they install at
 *       the worst possible moment. The compromise is Manual: nothing
 *       installs behind your back, and you update on purpose, which is
 *       what the win-update module does.
 */
static const osr_wintweak_service g_service_tweaks[] = {
    { "DiagTrack", 1, OSR_WINTWEAK_START_DISABLED,
      "%ProgramData%\\Microsoft\\Diagnosis\\ETLLogs", 1,
      "telemetry upload -- the main channel to Microsoft" },

    { "DPS", 1, OSR_WINTWEAK_START_DISABLED, NULL, 1,
      "diagnostic policy service -- built-in troubleshooters" },

    { "dmwappushservice", 1, OSR_WINTWEAK_START_DISABLED, NULL, 1,
      "WAP push -- Start menu ads and Explorer recommendations" },

    { "WSearch", 1, OSR_WINTWEAK_START_DISABLED,
      "%ProgramData%\\Microsoft\\Search\\Data\\Applications\\Windows", 1,
      "search indexer -- constant disk activity" },

    { "SysMain", 1, OSR_WINTWEAK_START_DISABLED, NULL, 1,
      "superfetch -- an HDD-era preloader" },

    { "Fax", 1, OSR_WINTWEAK_START_DISABLED, NULL, 0, "fax support" },

    { "wuauserv", 0, OSR_WINTWEAK_START_MANUAL, NULL, 1,
      "Windows Update -> Manual: updates when you ask, not mid-game" }
};
#define SERVICE_COUNT (sizeof(g_service_tweaks) / sizeof(g_service_tweaks[0]))

/* osrm_win_reg_tweaks -- the registry table and, through count when it is
 * not NULL, its length. For test/unit_c/wintweak_test.c. */
const osr_wintweak_reg *osrm_win_reg_tweaks(unsigned long *count) {
    if (count != NULL) *count = REG_COUNT;
    return g_reg_tweaks;
}

/* osrm_win_service_tweaks -- the service table and, through count when it is
 * not NULL, its length. For test/unit_c/wintweak_test.c. */
const osr_wintweak_service *osrm_win_service_tweaks(unsigned long *count) {
    if (count != NULL) *count = SERVICE_COUNT;
    return g_service_tweaks;
}

#ifdef _WIN32

/* apply_reg_rows -- apply the registry table. Without Administrator the HKLM
 * row is turned off in a local copy and reported once, so the HKCU rows still
 * apply instead of the pass failing midway. 1 when every applied row took. */
static int apply_reg_rows(int have_admin) {
    osr_wintweak_reg rows[REG_COUNT];
    unsigned long i;
    int skipped = 0;

    for (i = 0; i < REG_COUNT; i++) {
        osr_wintweak_hive hive;
        char subkey[512];
        rows[i] = g_reg_tweaks[i];
        if (!rows[i].enabled) continue;
        if (have_admin) continue;
        if (!osr_wintweak_split_key(rows[i].key, &hive, subkey, sizeof(subkey)))
            continue;
        if (hive == OSR_WINTWEAK_HIVE_HKLM) {
            rows[i].enabled = 0;
            skipped++;
        }
    }

    if (skipped > 0) {
        osr_warnf("win-tweaks: %d machine-wide setting(s) skipped -- they need "
                  "Administrator rights",
                  skipped);
    }
    return osr_wintweak_apply_reg(rows, REG_COUNT);
}

int osrm_win_tweaks(void) {
    int have_admin;
    int ok = 1;

    /* No theme layer here, and what other modules keep running on a theme
     * pass (their config verbs) would be a registry write. */
    if (osr_theme_only()) return osr_theme_only_skip("win-tweaks");

    /* One prompt, before any work and only when a row needs it. A declined
     * prompt is not fatal: the per-user settings still apply. */
    if (osr_wintweak_needs_admin_reg(g_reg_tweaks, REG_COUNT)
        || osr_wintweak_needs_admin_services(g_service_tweaks, SERVICE_COUNT)) {
        osr_elevate_now(
            "disabling services and enabling sudo are machine-wide changes.");
    }
    have_admin = osr_is_admin();

    osr_infof("win-tweaks: services");
    if (have_admin) {
        if (!osr_wintweak_apply_services(g_service_tweaks, SERVICE_COUNT))
            ok = 0;
    } else {
        osr_warnf(
            "win-tweaks: service changes skipped -- they need Administrator rights");
        ok = 0;
    }

    osr_infof("win-tweaks: Explorer, taskbar and snap settings");
    if (!apply_reg_rows(have_admin)) ok = 0;

    /* Explorer reads most of Advanced\ once, at startup, and restarting it
     * from under the user is not this module's call. */
    osr_infof("win-tweaks: sign out (or restart explorer.exe) for the Explorer "
              "and taskbar settings to take effect");

    if (ok) osr_successf("win-tweaks: applied");
    return ok;
}

#else /* !_WIN32 */

/* No registry and no SCM here; the tables above stay outside the guard for
 * test/unit_c/wintweak_test.c. */
int osrm_win_tweaks(void) { return 0; }

#endif /* _WIN32 */
