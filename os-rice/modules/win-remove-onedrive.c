/* modules/win-remove-onedrive.c -- uninstall OneDrive, unless an account is
 * still linked: files it keeps only in the cloud would stop opening here, and
 * an upload it has not finished would never finish. Unlinking is left to the
 * user, in OneDrive's own settings, where it shows what is not synced.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-remove-onedrive", win_remove_onedrive, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-restore-onedrive", win_restore_onedrive, OSR_WINDOWS,
           NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

/* Every loaded profile, not HKCU: the uninstall is for all accounts, and an
 * elevated run may be another account than the one signed in. */
#define FAIL_IF_LINKED                                                   \
    "if(Get-ItemProperty Registry::HKEY_USERS\\*\\Software\\Microsoft\\" \
    "OneDrive\\Accounts\\* -ErrorAction SilentlyContinue|"               \
    "Where-Object{$_.UserFolder}){exit 1}"

/* Windows keeps the installer; it brings the shell packages along. Not -Wait:
 * that waits for OneDrive too, which the installer starts. The handle has to
 * be read while the process lives, or there is no exit code. */
#define INSTALL                                                          \
    "$s=@($env:SystemRoot+'\\System32\\OneDriveSetup.exe',"              \
    "$env:SystemRoot+'\\SysWOW64\\OneDriveSetup.exe')|"                  \
    "Where-Object{Test-Path $_}|Select-Object -First 1;"                 \
    "if(-not $s){throw 'no OneDriveSetup.exe in Windows'};"              \
    "$p=Start-Process $s '/allusers /silent' -PassThru;$null=$p.Handle;" \
    "$p.WaitForExit();exit $p.ExitCode"

static const osr_wintweak_app apps[] = { { "Microsoft.OneDriveSync", NULL },
                                         { "Microsoft.OneDrive.Photos", NULL },
                                         { NULL, NULL } };

int osrm_win_remove_onedrive(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-remove-onedrive");

    if (!osr_wintweak_run_ps("checking that no OneDrive account is linked",
                             FAIL_IF_LINKED)) {
        osr_warnf(
            "win-remove-onedrive: not removed. Let OneDrive finish syncing, "
            "then unlink this PC in its settings and run this again");
        return 0;
    }

    if (!osr_wintweak_uninstall("removing OneDrive", "OneDriveSetup.exe", ""))
        return 0;
    return osr_wintweak_remove_apps("removing OneDrive's shell packages", apps);
}

int osrm_win_restore_onedrive(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-restore-onedrive");
    return osr_wintweak_run_ps("installing OneDrive", INSTALL);
}
