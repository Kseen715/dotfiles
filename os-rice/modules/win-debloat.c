/* modules/win-debloat.c -- two third-party debloat tools for what
 * modules/win-tweaks.c does not do itself (removing preinstalled apps, the
 * big vendor tweak catalogues): win-debloat (Raphire's Win11Debloat) and
 * win-winutil (Chris Titus Tech's WinUtil).
 *
 * Each is "fetch a vendor script and run it", one call to the helper
 * lib/build_win.c provides for the map's `script:` provider; only the URL and
 * the name differ, hence one file. They stay separate, opt-in modules: both
 * hand the machine to a script fetched at run time from someone else's
 * server, a decision to make per run, not one a rice install makes for you.
 *
 * modules/win-data/winutils.json is a saved tweak selection for WinUtil's
 * own UI, not an argument this module passes; modules/WINDOWS.md says how
 * to load it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/build.h"

#include <stddef.h>

OSR_MODULE("win-debloat", win_debloat, OSR_WINDOWS, NOT_THEMABLE)
/* 10240 is the first Windows 10. */
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

OSR_MODULE("win-winutil", win_winutil, OSR_WINDOWS, NOT_THEMABLE)
OSR_NEED("windows", ">=", "10240", NEED_FAIL)
OSR_NEED("admin", "==", "yes", NEED_FAIL)

#ifdef _WIN32

/* run_vendor_tool -- run the vendor script at url through
 * osr_run_install_script (`irm <url> | iex`, as each vendor's README says).
 * Returns 1 when it completed. */
static int run_vendor_tool(const char *name, const char *url,
                           const char *what) {
    osr_infof("%s: %s", name, what);
    osr_infof("%s: this runs code fetched from %s -- read it there if you have "
              "not before",
              name, url);

    if (!osr_run_install_script(url, name)) {
        osr_warnf("%s: the vendor script did not complete", name);
        return 0;
    }
    osr_successf("%s: finished", name);
    return 1;
}

int osrm_win_debloat(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-debloat");

    return run_vendor_tool(
        "win-debloat", "https://debloat.raphi.re/",
        "Raphire's Win11Debloat -- removes preinstalled apps and "
        "the bulk of Microsoft's advertising surfaces");
}

int osrm_win_winutil(void) {
    if (osr_theme_only()) return osr_theme_only_skip("win-winutil");

    return run_vendor_tool(
        "win-winutil", "https://christitus.com/win",
        "Chris Titus Tech's WinUtil -- an interactive tweak/install "
        "GUI; it opens a window and waits for you");
}

#else /* !_WIN32 */

/* Both tools are PowerShell scripts for a Windows install. */
int osrm_win_debloat(void) { return 0; }
int osrm_win_winutil(void) { return 0; }

#endif /* _WIN32 */
