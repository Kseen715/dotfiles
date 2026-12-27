/* modules/win-remove-productivity.c -- remove Teams, the new Outlook, To Do and
 * Sticky Notes. What they keep in a Microsoft account stays there; a note that
 * was never synced goes with the app.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-remove-productivity", win_remove_productivity, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-productivity", win_restore_productivity, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

static const osr_wintweak_app apps[] = {
    { "MSTeams", "XP8BT8DW290MPQ" },
    { "Microsoft.OutlookForWindows", "9NRX63209R7B" },
    { "Microsoft.Todos", "9NBLGGH5R558" },
    { "Microsoft.MicrosoftStickyNotes", "9NBLGGH4QGHW" },
    { NULL, NULL }
};

int osrm_win_remove_productivity(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-productivity");
    return osr_wintweak_remove_apps(
        "removing Teams, Outlook, To Do and Sticky Notes", apps);
}

int osrm_win_restore_productivity(void) {
    if (osr_theme_only())
        return osr_theme_only_skip("win-restore-productivity");
    return osr_wintweak_restore_apps(
        "installing Teams, Outlook, To Do and Sticky Notes", apps);
}
