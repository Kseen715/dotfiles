/* lib/wintweak.h -- what the win- modules do to a Windows machine: write a
 * registry value, stop or disable a service, remove an app. A module is a
 * table of rows and a call; what a good tweak is, is its business.
 *
 * Registry and services go through the Win32 API directly (RegCreateKeyEx,
 * OpenSCManager/ChangeServiceConfig), never powershell.exe: a compiled core
 * that spawns PowerShell to set a DWORD would carry the dependency it exists
 * to remove, and its execution policy besides.
 *
 * A missing registry KEY is created (a machine that never had
 * TaskbarDeveloperSettings or the Sudo key must still get them), and a
 * service this machine does not have is reported and skipped, not counted as
 * a failure.
 *
 * The parsing half and the scripts are pure and build everywhere, for
 * test/unit_c/wintweak_test.c; everything else changes the machine it runs on.
 *
 * C89, and C89 + Win32.
 */
#ifndef OSR_WINTWEAK_H
#define OSR_WINTWEAK_H

#include "common.h"

/* The two hives the tables use: HKCU for the per-user settings,
 * HKLM for the machine-wide ones. No others are
 * accepted: an HKCR/HKU row would be a new decision. */
typedef enum {
    OSR_WINTWEAK_HIVE_NONE = 0,
    OSR_WINTWEAK_HIVE_HKCU,
    OSR_WINTWEAK_HIVE_HKLM
} osr_wintweak_hive;

/* Set-Service -StartupType's values, plus KEEP for a row that only stops a
 * service without changing how it starts. */
typedef enum {
    OSR_WINTWEAK_START_KEEP = 0,
    OSR_WINTWEAK_START_AUTOMATIC,
    OSR_WINTWEAK_START_MANUAL,
    OSR_WINTWEAK_START_DISABLED
} osr_wintweak_start;

/* One registry tweak. enabled == 0 keeps a row that is known but not
 * applied: the decision not to apply it is itself information, and turning
 * it back on is a one-character edit. `note` is what the applied line
 * prints. */
typedef struct {
    const char *key;  /* "HKCU:Software\\..." -- see osr_wintweak_split_key */
    const char *name; /* value name, e.g. "HideFileExt" */
    unsigned long value; /* the DWORD to write */
    int enabled;
    const char *note; /* short human description, used as the log line */
} osr_wintweak_reg;

/* One service tweak. A row may stop the service, change its start type,
 * purge the cache directory it leaves behind, or any combination (telemetry
 * stops + disables + purges, wuauserv only changes its start type).
 */
typedef struct {
    const char *service;      /* service key name, e.g. "DiagTrack" */
    int stop;                 /* Stop-Service -Force */
    osr_wintweak_start start; /* Set-Service -StartupType */
    const char *purge;        /* NULL, or a path that may use %VAR% */
    int enabled;
    const char *note;
} osr_wintweak_service;

/* --- parsing (portable, no OS dependency) --------------------------------- */

/* osr_wintweak_split_key -- split "HKCU:Software\Foo" into a hive and the
 * subkey below it. Accepts the PowerShell spelling ("HKCU:...", with or
 * without a separator after the colon) and the long form
 * ("HKEY_CURRENT_USER\..."). Returns 1 and fills *hive and
 * subkey_out on success; 0 (hive NONE, subkey_out empty) for an unknown
 * prefix, a missing subkey, or a subkey too long for the buffer: a
 * truncated registry path must never be written to.
 */
int osr_wintweak_split_key(const char *spec, osr_wintweak_hive *hive,
                           char *subkey_out, unsigned long out_sz);

/* osr_wintweak_hive_name -- "HKCU" | "HKLM" | "?" (for messages). */
const char *osr_wintweak_hive_name(osr_wintweak_hive hive);

/* osr_wintweak_start_name -- "Automatic" | "Manual" | "Disabled" |
 * "unchanged", the words Set-Service itself uses. */
const char *osr_wintweak_start_name(osr_wintweak_start start);

/* osr_wintweak_needs_admin_reg -- 1 when an enabled row writes HKLM. Asked
 * before any work, so the one UAC prompt lands at the top of the run, the way
 * `osr install` warms sudo once (lib/elevate.h), and only when a row needs
 * it. */
int osr_wintweak_needs_admin_reg(const osr_wintweak_reg *rows,
                                 unsigned long count);
/* osr_wintweak_needs_admin_services -- 1 when any row is enabled: the SCM
 * refuses every config change to a non-admin. */
int osr_wintweak_needs_admin_services(const osr_wintweak_service *rows,
                                      unsigned long count);

/* --- the scripts (portable: they only compose text) ------------------------
 * Appx packages and scheduled tasks have no plain C API, so these go through
 * Windows PowerShell. A script holds no double quote and no percent sign: it
 * travels inside "..." on a cmd.exe line.
 * ------------------------------------------------------------------------- */

/* osr_wintweak_app -- a Store app: its Appx package, and the Store's id for it,
 * NULL for one that nothing here brings back. A table ends with a NULL name. */
typedef struct {
    const char *name;
    const char *store_id;
} osr_wintweak_app;

/* osr_wintweak_apps_script -- append the script that removes apps, for every
 * account and from the image new accounts are made from. It exits 1 when one
 * is still installed. */
void osr_wintweak_apps_script(Str *out, const osr_wintweak_app *apps);

/* osr_wintweak_restore_script -- append the script that installs apps from the
 * Store for the account that runs it, skipping those it has. It exits 1 when
 * one is still missing. */
void osr_wintweak_restore_script(Str *out, const osr_wintweak_app *apps);

/* osr_wintweak_uninstall_script -- append the script that runs the uninstaller
 * a desktop app registered under Uninstall\key, with args added, and waits
 * for that key to go. An app that is not there is success. */
void osr_wintweak_uninstall_script(Str *out, const char *key, const char *args);

#ifdef _WIN32

/* --- the three verbs (Windows only) --------------------------------------- */

/* osr_wintweak_set_dword -- write `value` as a REG_DWORD at key_spec\name,
 * creating the key first if this machine does not have it. 1 on success.
 */
int osr_wintweak_set_dword(const char *key_spec, const char *name,
                           unsigned long value);

/* osr_wintweak_delete_value -- delete key_spec\name, which puts a policy back
 * to "not configured". A value that is not there is success. */
int osr_wintweak_delete_value(const char *key_spec, const char *name);

/* osr_wintweak_stop_service -- Stop-Service -Force: stop the service's
 * running dependents first, then the service itself, and wait for it to
 * report STOPPED. 1 when it is stopped (including "already was" and "this
 * machine has no such service"), 0 on a real failure.
 */
int osr_wintweak_stop_service(const char *service);

/* osr_wintweak_start_service -- Start-Service, without waiting for it to run.
 * 1 when it was started, already runs, or this machine has none. */
int osr_wintweak_start_service(const char *service);

/* osr_wintweak_set_service_start -- Set-Service -StartupType. KEEP is a
 * successful no-op. 1 on success (or when there is no such service).
 */
int osr_wintweak_set_service_start(const char *service,
                                   osr_wintweak_start start);

/* osr_wintweak_purge_path -- Remove-Item -Recurse -Force -ErrorAction
 * SilentlyContinue: expand %VAR% in `path_spec`, then delete it whole. A
 * path that is not there is success: these are caches, and the point is
 * only that they are gone.
 */
int osr_wintweak_purge_path(const char *path_spec);

/* --- applying a whole table (Windows only) -------------------------------- */

/* osr_wintweak_apply_reg -- write every enabled row in order, one log line
 * each. A failing row warns and the rest still run, the non-fatal contract of
 * a module in an install run. 1 only when every enabled row succeeded. */
int osr_wintweak_apply_reg(const osr_wintweak_reg *rows, unsigned long count);
/* osr_wintweak_apply_services -- the same for service rows: stop, purge, set
 * the start type. 1 only when every enabled row succeeded. */
int osr_wintweak_apply_services(const osr_wintweak_service *rows,
                                unsigned long count);

/* osr_wintweak_clear_reg -- osr_wintweak_delete_value for every enabled row:
 * osr_wintweak_apply_reg undone, for a table of policies. */
int osr_wintweak_clear_reg(const osr_wintweak_reg *rows, unsigned long count);

/* osr_wintweak_disable_service -- one service stopped and set to Disabled:
 * the whole of a module that turns one off. note says what it was. */
int osr_wintweak_disable_service(const char *service, const char *note);
/* osr_wintweak_enable_service -- the same service set to Automatic, its start
 * type as shipped, and started. */
int osr_wintweak_enable_service(const char *service, const char *note);

/* --- running the scripts (Windows only) ----------------------------------- */

/* osr_wintweak_run_ps -- run script in Windows PowerShell as a step called
 * desc, stopping at its first error. 1 when it exited 0; a failure is shown,
 * never fatal. */
int osr_wintweak_run_ps(const char *desc, const char *script);
/* osr_wintweak_remove_apps -- osr_wintweak_apps_script, run. */
int osr_wintweak_remove_apps(const char *desc, const osr_wintweak_app *apps);
/* osr_wintweak_restore_apps -- osr_wintweak_restore_script, run. */
int osr_wintweak_restore_apps(const char *desc, const osr_wintweak_app *apps);
/* osr_wintweak_uninstall -- osr_wintweak_uninstall_script, run. */
int osr_wintweak_uninstall(const char *desc, const char *key, const char *args);

#endif /* _WIN32 */

#endif /* OSR_WINTWEAK_H */
