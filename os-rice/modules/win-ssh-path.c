/* modules/win-ssh-path.c -- give PowerShell in an SSH session the user's PATH,
 * where winget and what it installs are: sshd may start a session with the
 * system's PATH alone.
 *
 * A line in the profiles of Windows PowerShell and PowerShell 7 adds it, in SSH
 * sessions only. A profile is a script, so the account's execution policy for
 * Windows PowerShell becomes RemoteSigned where scripts are off; a policy that
 * was chosen is left alone. PowerShell 7 has its own policy, RemoteSigned as
 * installed.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/wintweak.h"

#include <stddef.h>

OSR_MODULE("win-ssh-path", win_ssh_path, OSR_WINDOWS, NOT_THEMABLE)
/* 10240 is the first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)

/* This runs under -ExecutionPolicy Bypass, the Process scope, so $now looks
 * past that one, and Set-ExecutionPolicy reports it as an override: hence the
 * catch, with $now asked again. PowerShell 7's profile is written even where it
 * is not installed yet, so the order of the modules does not matter. A profile
 * keeps its encoding, as Add-Content would write ANSI into a UTF-16 file. */
static const char *const ssh_path[] = {
    "$now={Get-ExecutionPolicy -List|Where-Object{$_.Scope -ne 'Process' ",
    "-and $_.ExecutionPolicy -ne 'Undefined'}|",
    "Select-Object -First 1 -ExpandProperty ExecutionPolicy};",
    "$e=& $now;if($null -eq $e -or $e -eq 'Restricted'){",
    "try{Set-ExecutionPolicy RemoteSigned -Scope CurrentUser -Force}catch{};",
    "$e=& $now};",
    "if($null -eq $e -or $e -eq 'Restricted' -or $e -eq 'AllSigned'){",
    "throw ('the execution policy keeps profiles from running: '+$e)};",

    "$line='if($env:SSH_CONNECTION){$env:Path+='';''+",
    "[Environment]::GetEnvironmentVariable(''Path'',''User'')} # os-rice';",
    "$docs=[Environment]::GetFolderPath('MyDocuments');",
    "foreach($p in $PROFILE.CurrentUserAllHosts,",
    "($docs+'\\PowerShell\\profile.ps1')){$enc='Default';$old='';",
    "if(Test-Path $p){$old=[IO.File]::ReadAllText($p);",
    "if(([IO.File]::ReadAllBytes($p)+0)[0] -eq 255){$enc='Unicode'}};",
    "if(-not $old.Contains($line)){",
    "New-Item -ItemType Directory -Force (Split-Path $p)|Out-Null;",
    "Add-Content $p '',$line -Encoding $enc}}",
    NULL
};

#ifdef _WIN32

int osrm_win_ssh_path(void) {
    Str script;
    int ok;

    if (osr_theme_only()) return osr_theme_only_skip("win-ssh-path");

    str_init(&script);
    str_addlines(&script, ssh_path);
    ok = osr_wintweak_run_ps("adding the user's PATH to SSH sessions",
                             str_text(&script));
    str_free(&script);
    if (ok) osr_successf("win-ssh-path: open a new SSH session to use it");
    return ok;
}

#else /* !_WIN32 */

/* For the unit test, which includes this file for its script. */
int osrm_win_ssh_path(void) { return 0; }

#endif /* _WIN32 */
