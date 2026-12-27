/* modules/win-remove-bloat.c -- take out what Windows 10 and 11 add that nobody
 * asked for: the stock apps, Copilot, Widgets, telemetry, suggested content,
 * Edge's launch at sign-in and the offline maps service. win-restore-bloat
 * puts them back.
 *
 * Only what breaks nothing else is here. A part some people use has a module
 * of its own (win-remove-onedrive, win-remove-phone-link, ...), and the
 * services that are a matter of taste are win-tweaks'.
 *
 * Two apps take a little with them: Get Help hosts the Settings
 * troubleshooters, Bing Search the web results in Start.
 *
 * Restoring is for the account that runs it. Edge writes its own sign-in entry
 * again once the policies are gone and its startup boost is on.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-remove-bloat", win_remove_bloat, OSR_WINDOWS, NOT_THEMABLE)
/* 10240 is the first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-bloat", win_restore_bloat, OSR_WINDOWS, NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

#define POLICIES "HKLM:Software\\Policies\\Microsoft\\"
#define CONTENT \
    "HKCU:Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager"

static const osr_wintweak_app bloat_apps[] = {
    { "Clipchamp.Clipchamp", "9P1J8S7CCWWT" },
    { "Microsoft.BingNews", "9WZDNCRFHVFW" },
    { "Microsoft.BingWeather", "9WZDNCRFJ3Q2" },
    { "Microsoft.BingSearch", "9NZBF4GT040C" },
    { "Microsoft.MicrosoftSolitaireCollection", "9WZDNCRFHWD2" },
    { "Microsoft.WindowsFeedbackHub", "9NBLGGH4R32N" },
    { "Microsoft.GetHelp", "9PKDZBMV1H3T" },
    { "Microsoft.Windows.DevHome", "9N8MHTPHNGVV" },
    { "Microsoft.PowerAutomateDesktop", "9NFTCH6J7FHV" },
    { "Microsoft.MicrosoftOfficeHub", "9WZDNCRD29V9" },
    { "Microsoft.StartExperiencesApp", "9PC1H9VN18CM" },
    /* Copilot as the Store has it; it may also be a desktop app. */
    { "Microsoft.Copilot", "9NHT9RB2F4HD" },
    /* Widgets */
    { "MicrosoftWindows.Client.WebExperience", "9MSSGKG348SP" },
    { "Microsoft.WidgetsPlatformRuntime", "9N3RK8ZV2ZR8" },
    { NULL, NULL }
};

/* Deleted to restore. The Widgets policy, Dsh\AllowNewsAndInterests, is not
 * here: Windows' UCPD driver denies it to everyone but Windows, and removing
 * the Widgets apps does the job. */
static const osr_wintweak_reg bloat_policies[] = {
    /* Only Enterprise and Education obey 0; the others read it as 1, the
     * least they can be set to. */
    { POLICIES "Windows\\DataCollection", "AllowTelemetry", 0, 1,
      "the least telemetry this edition allows" },

    /* These two are for Enterprise and Education as well: what works on Home
     * and Pro is bloat_content. */
    { POLICIES "Windows\\CloudContent", "DisableWindowsConsumerFeatures", 1, 1,
      "no apps installed by advertising" },
    { POLICIES "Windows\\CloudContent", "DisableSoftLanding", 1, 1,
      "no Windows tips" },

    { POLICIES "Edge", "StartupBoostEnabled", 0, 1,
      "Edge does not start at sign-in" },
    { POLICIES "Edge", "BackgroundModeEnabled", 0, 1,
      "Edge does not stay running once closed" }
};
#define POLICY_COUNT (sizeof(bloat_policies) / sizeof(bloat_policies[0]))

/* All off, where Windows has them on: 1 to restore. */
static const osr_wintweak_reg bloat_content[] = {
    { CONTENT, "SilentInstalledAppsEnabled", 0, 1,
      "no silently installed apps" },
    { CONTENT, "PreInstalledAppsEnabled", 0, 1, "no suggested app tiles" },
    { CONTENT, "OemPreInstalledAppsEnabled", 0, 1, "no vendor app tiles" },
    { CONTENT, "SoftLandingEnabled", 0, 1, "no tips about Windows" },
    { CONTENT, "SystemPaneSuggestionsEnabled", 0, 1,
      "no suggestions in Start" },
    { CONTENT, "SubscribedContent-338388Enabled", 0, 1,
      "no suggested apps in Start" },
    { CONTENT, "SubscribedContent-338389Enabled", 0, 1,
      "no tips and suggestions as notifications" },
    { CONTENT, "SubscribedContent-338393Enabled", 0, 1,
      "no suggested content in Settings" },
    { CONTENT, "SubscribedContent-353694Enabled", 0, 1,
      "no suggested content in Settings" },
    { CONTENT, "SubscribedContent-353696Enabled", 0, 1,
      "no suggested content in Settings" }
};
#define CONTENT_COUNT (sizeof(bloat_content) / sizeof(bloat_content[0]))

static const osr_wintweak_service bloat_services[] = {
    { "DiagTrack", 1, OSR_WINTWEAK_START_DISABLED, NULL, 1,
      "telemetry upload" },
    { "MapsBroker", 1, OSR_WINTWEAK_START_DISABLED, NULL, 1,
      "offline maps downloads" }
};
#define SERVICE_COUNT (sizeof(bloat_services) / sizeof(bloat_services[0]))

/* Names made per account and per machine, so they are matched, not listed. */
#define DISABLE_AD_TASKS                                           \
    "Get-ScheduledTask -TaskPath '\\SoftLanding\\*' -ErrorAction " \
    "SilentlyContinue|Disable-ScheduledTask|Out-Null"
#define ENABLE_AD_TASKS                                            \
    "Get-ScheduledTask -TaskPath '\\SoftLanding\\*' -ErrorAction " \
    "SilentlyContinue|Enable-ScheduledTask|Out-Null"
#define DROP_EDGE_LAUNCH                                             \
    "$r='HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Run';" \
    "if(Test-Path $r){@((Get-Item $r).Property) -like "              \
    "'MicrosoftEdgeAutoLaunch_*'|ForEach-Object{"                    \
    "Remove-ItemProperty $r $_}}"

#ifdef _WIN32

int osrm_win_remove_bloat(void) {
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("win-remove-bloat");

    if (!osr_wintweak_apply_reg(bloat_policies, POLICY_COUNT)) ok = 0;
    if (!osr_wintweak_apply_reg(bloat_content, CONTENT_COUNT)) ok = 0;
    if (!osr_wintweak_apply_services(bloat_services, SERVICE_COUNT)) ok = 0;

    if (!osr_wintweak_run_ps("disabling the suggested content tasks",
                             DISABLE_AD_TASKS))
        ok = 0;
    if (!osr_wintweak_run_ps("removing Edge from sign-in", DROP_EDGE_LAUNCH))
        ok = 0;

    if (!osr_wintweak_remove_apps("removing the stock apps", bloat_apps))
        ok = 0;
    if (!osr_wintweak_uninstall("removing Copilot", "Microsoft Copilot",
                                "--force-uninstall"))
        ok = 0;

    if (ok) osr_successf("win-remove-bloat: applied, sign out to finish");
    return ok;
}

/* restore_content -- every suggested content switch back on. */
static int restore_content(void) {
    size_t i;
    int ok = 1;

    for (i = 0; i < CONTENT_COUNT; i++)
        if (!osr_wintweak_set_dword(bloat_content[i].key, bloat_content[i].name,
                                    1))
            ok = 0;
    return ok;
}

int osrm_win_restore_bloat(void) {
    size_t i;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("win-restore-bloat");

    if (!osr_wintweak_clear_reg(bloat_policies, POLICY_COUNT)) ok = 0;
    if (!restore_content()) ok = 0;
    for (i = 0; i < SERVICE_COUNT; i++)
        if (!osr_wintweak_enable_service(bloat_services[i].service,
                                         bloat_services[i].note))
            ok = 0;
    if (!osr_wintweak_run_ps("enabling the suggested content tasks",
                             ENABLE_AD_TASKS))
        ok = 0;

    if (!osr_wintweak_restore_apps("installing the stock apps from the Store",
                                   bloat_apps))
        ok = 0;
    if (ok) osr_successf("win-restore-bloat: restored, sign out to finish");
    return ok;
}

#else /* !_WIN32 */

/* The tables above stay outside the guard for test/unit_c/wintweak_test.c. */
int osrm_win_remove_bloat(void) { return 0; }
int osrm_win_restore_bloat(void) { return 0; }

#endif /* _WIN32 */
