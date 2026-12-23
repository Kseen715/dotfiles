/* modules/pwsh.c -- PowerShell 7 and the profile it reads. Windows only: the
 * POSIX branch is empty. Not win-pwsh: like fastfetch, it installs a program
 * and paints its config, which the win- group does not.
 *
 * No theme layer: the profile is dotfiles-owned, since it wires up the prompt
 * engine and the shell's behaviour, so a theme-only run does nothing here.
 *
 * The profile path is asked of pwsh itself, never assembled from
 * %USERPROFILE%\Documents: a redirected or OneDrive-moved Documents folder
 * makes the two disagree, and the shell silently reads a different file.
 *
 * C89.
 */
#include "../lib/module.h"

#include <stddef.h>

OSR_MODULE("pwsh", pwsh, OSR_WINDOWS, NOT_THEMABLE)
/* The first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)

#ifdef _WIN32

int osrm_pwsh(void) {
    static const char *const pkgs[] = { "pwsh", NULL };
    char *argv[6];
    Str profile, src;
    int ok;

    ok = osr_pkg_install_step("Installing PowerShell 7", pkgs);

    argv[0] = (char *)"pwsh";
    argv[1] = (char *)"-NoLogo";
    argv[2] = (char *)"-NoProfile";
    argv[3] = (char *)"-Command";
    argv[4] = (char *)"$PROFILE.CurrentUserCurrentHost";
    argv[5] = NULL;
    str_init(&profile);
    if (!osr_run_capture(argv, &profile)) profile.len = 0;
    str_trim_trailing(&profile, '\n');
    str_trim_trailing(&profile, '\r');

    if (profile.len == 0) {
        osr_warn(
            "pwsh: could not ask pwsh for its own profile path; is pwsh installed?");
        str_free(&profile);
        return 0;
    }

    str_init(&src);
    str_addzz(&src, osr_mod_dotfiles(),
              "/PowerShell7-profile/Microsoft.PowerShell_profile.ps1",
              (const char *)NULL);
    ok = osr_install_layer(str_text(&src), str_text(&profile)) && ok;
    if (ok) osr_successf("pwsh: profile installed -> %s", str_text(&profile));

    str_freev(&src, &profile, (Str *)NULL);
    return ok;
}

#else /* !_WIN32 */

/* Nothing in this tree's POSIX shell layers reads a pwsh profile, and the
 * module's row says OSR_WINDOWS, so this is never reached. */
int osrm_pwsh(void) { return 0; }

#endif /* _WIN32 */
