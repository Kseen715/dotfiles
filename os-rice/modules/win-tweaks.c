/* modules/win-tweaks.c -- the OS debloat/tweak pass: telemetry, diagnostics,
 * search indexing, superfetch and Windows Update's start type, plus the
 * Explorer/taskbar/snap registry settings and the `sudo` switch.
 *
 * The policy is two tables at the bottom, (setting, value) rows read top to
 * bottom, each with its rationale (what the service costs, what breaks if it
 * is off). The mechanism sits above them and knows nothing of what a good
 * tweak is. It calls the Win32 API directly (RegCreateKeyEx,
 * OpenSCManager/ChangeServiceConfig), never powershell.exe: a compiled core
 * that spawns PowerShell to set a DWORD would carry the dependency it exists
 * to remove, and its execution policy besides.
 *
 * A missing registry KEY is created (a machine that never had
 * TaskbarDeveloperSettings or the Sudo key must still get them), and a
 * service this machine does not have is reported and skipped, not counted as
 * a failure.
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
 * The parsing half (osr_wintweak_split_key, the needs_admin predicates) and
 * both tables are pure and build everywhere, so test/unit_c/wintweak_test.c
 * asserts the policy on any host; everything else changes the machine it
 * runs on.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/elevate.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

OSR_MODULE("win-tweaks", win_tweaks, OSR_WINDOWS, NOT_THEMABLE)

/* ===========================================================================
 * the vocabulary: three verbs, and the two row types that drive them
 * ======================================================================== */

/* The two hives the tables use: HKCU for the per-user Explorer/taskbar
 * settings, HKLM for the one machine-wide row (Sudo). No others are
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

/* --- the three verbs (Windows only) --------------------------------------- */

/* osr_wintweak_set_dword -- write `value` as a REG_DWORD at key_spec\name,
 * creating the key first if this machine does not have it. 1 on success.
 */
int osr_wintweak_set_dword(const char *key_spec, const char *name,
                           unsigned long value);

/* osr_wintweak_stop_service -- Stop-Service -Force: stop the service's
 * running dependents first, then the service itself, and wait for it to
 * report STOPPED. 1 when it is stopped (including "already was" and "this
 * machine has no such service"), 0 on a real failure.
 */
int osr_wintweak_stop_service(const char *service);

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

/* --- parsing ------------------------------------------------------------- */

/* prefix_len -- strlen(prefix) when spec starts with prefix, compared
 * case-insensitively, and a separator (':', '\\', '/') or the end follows it;
 * 0 otherwise. */
static unsigned long prefix_len(const char *spec, const char *prefix) {
    unsigned long i;
    char next;

    for (i = 0; prefix[i] != '\0'; i++) {
        char a = spec[i];
        char b = prefix[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
    }
    next = spec[i];
    if (next != ':' && next != '\\' && next != '/' && next != '\0') return 0;
    return i;
}

int osr_wintweak_split_key(const char *spec, osr_wintweak_hive *hive,
                           char *subkey_out, unsigned long out_sz) {
    static const struct {
        const char *name;
        osr_wintweak_hive hive;
    } hives[] = { { "HKEY_CURRENT_USER", OSR_WINTWEAK_HIVE_HKCU },
                  { "HKEY_LOCAL_MACHINE", OSR_WINTWEAK_HIVE_HKLM },
                  { "HKCU", OSR_WINTWEAK_HIVE_HKCU },
                  { "HKLM", OSR_WINTWEAK_HIVE_HKLM } };
    unsigned long n = 0;
    unsigned long len;
    size_t i;

    if (hive != NULL) *hive = OSR_WINTWEAK_HIVE_NONE;
    if (subkey_out != NULL && out_sz > 0) subkey_out[0] = '\0';
    if (spec == NULL || subkey_out == NULL || out_sz == 0) return 0;

    for (i = 0; i < sizeof(hives) / sizeof(hives[0]); i++) {
        n = prefix_len(spec, hives[i].name);
        if (n > 0) break;
    }
    if (n == 0) return 0;

    /* Everything between the hive name and the subkey is separator noise:
     * PowerShell's own provider path is "HKCU:\Foo", the tables write
     * "HKCU:Foo", and the long form uses a plain backslash. */
    spec += n;
    while (*spec == ':' || *spec == '\\' || *spec == '/') spec++;
    if (*spec == '\0') return 0;

    len = (unsigned long)strlen(spec);
    if (len >= out_sz) return 0;
    memcpy(subkey_out, spec, len);
    subkey_out[len] = '\0';

    if (hive != NULL) *hive = hives[i].hive;
    return 1;
}

const char *osr_wintweak_hive_name(osr_wintweak_hive hive) {
    if (hive == OSR_WINTWEAK_HIVE_HKCU) return "HKCU";
    if (hive == OSR_WINTWEAK_HIVE_HKLM) return "HKLM";
    return "?";
}

const char *osr_wintweak_start_name(osr_wintweak_start start) {
    if (start == OSR_WINTWEAK_START_AUTOMATIC) return "Automatic";
    if (start == OSR_WINTWEAK_START_MANUAL) return "Manual";
    if (start == OSR_WINTWEAK_START_DISABLED) return "Disabled";
    return "unchanged";
}

int osr_wintweak_needs_admin_reg(const osr_wintweak_reg *rows,
                                 unsigned long count) {
    unsigned long i;
    for (i = 0; i < count; i++) {
        osr_wintweak_hive hive;
        char subkey[512];
        if (!rows[i].enabled) continue;
        if (!osr_wintweak_split_key(rows[i].key, &hive, subkey, sizeof(subkey)))
            continue;
        if (hive == OSR_WINTWEAK_HIVE_HKLM) return 1;
    }
    return 0;
}

int osr_wintweak_needs_admin_services(const osr_wintweak_service *rows,
                                      unsigned long count) {
    unsigned long i;
    for (i = 0; i < count; i++) {
        if (rows[i].enabled) return 1;
    }
    return 0;
}

#ifdef _WIN32

/* STOP_TIMEOUT_MS -- how long to wait for a stopping service to actually
 * report STOPPED. Stop-Service's own default wait is 30s; nothing here has
 * any reason to differ. */
#define STOP_TIMEOUT_MS 30000
#define STOP_POLL_MS    250

/* DEPENDENT_DEPTH -- EnumDependentServices reports direct dependents, so a
 * dependent that itself has dependents needs another pass. Three levels is
 * far past anything Windows actually ships (DiagTrack's chain is one deep)
 * and keeps the recursion provably finite. */
#define DEPENDENT_DEPTH 3

/* hive_handle -- the predefined HKEY for hive, NULL for NONE. */
static HKEY hive_handle(osr_wintweak_hive hive) {
    if (hive == OSR_WINTWEAK_HIVE_HKCU) return HKEY_CURRENT_USER;
    if (hive == OSR_WINTWEAK_HIVE_HKLM) return HKEY_LOCAL_MACHINE;
    return NULL;
}

/* denied_hint -- when err is ACCESS_DENIED, warn that `what` needs
 * Administrator rights: the one error worth translating, since here it always
 * means the run is not elevated. Any other error is a number to look up. */
static void denied_hint(DWORD err, const char *what) {
    if (err == ERROR_ACCESS_DENIED) {
        osr_warnf("%s: access denied -- this needs Administrator rights", what);
    }
}

int osr_wintweak_set_dword(const char *key_spec, const char *name,
                           unsigned long value) {
    /* Over 40 lines: each registry call reports its own failure. */
    osr_wintweak_hive hive;
    char subkey[512];
    HKEY root;
    HKEY key;
    DWORD dword;
    DWORD disposition;
    LONG rc;

    if (!osr_wintweak_split_key(key_spec, &hive, subkey, sizeof(subkey))) {
        osr_warnf("registry: unusable key path '%s'", key_spec);
        return 0;
    }
    root = hive_handle(hive);
    if (root == NULL) return 0;

    /* RegCreateKeyEx, not RegOpenKeyEx: a stock machine may lack the key
     * (TaskbarDeveloperSettings until that settings page was opened once, Sudo
     * on a build older than the feature), and creating it is what the setting
     * means. */
    rc = RegCreateKeyExA(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE,
                         KEY_SET_VALUE, NULL, &key, &disposition);
    if (rc != ERROR_SUCCESS) {
        osr_warnf("registry: cannot open %s\\%s (error %lu)",
                  osr_wintweak_hive_name(hive), subkey, (unsigned long)rc);
        denied_hint((DWORD)rc, "registry");
        return 0;
    }

    dword = (DWORD)value;
    rc = RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&dword,
                        (DWORD)sizeof(dword));
    RegCloseKey(key);

    if (rc != ERROR_SUCCESS) {
        osr_warnf("registry: cannot write %s\\%s\\%s (error %lu)",
                  osr_wintweak_hive_name(hive), subkey, name,
                  (unsigned long)rc);
        denied_hint((DWORD)rc, "registry");
        return 0;
    }
    return 1;
}

/* open_scm -- the service control manager, or NULL with one warning. */
static SC_HANDLE open_scm(DWORD access) {
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, access);
    if (scm == NULL) {
        DWORD err = GetLastError();
        osr_warnf(
            "services: cannot open the service control manager (error %lu)",
            (unsigned long)err);
        denied_hint(err, "services");
    }
    return scm;
}

/* service_missing -- 1 when an OpenService error only means the machine has
 * no such service, which is not an error here: the tables carry rows (fax,
 * anything a later edition drops) that plenty of machines do not have. */
static int service_missing(DWORD err) {
    return err == ERROR_SERVICE_DOES_NOT_EXIST;
}

/* wait_for_stopped -- poll svc until it reports STOPPED, for up to
 * STOP_TIMEOUT_MS. 1 when it stopped, 0 on a timeout or a failed query. */
static int wait_for_stopped(SC_HANDLE svc) {
    SERVICE_STATUS status;
    DWORD waited = 0;

    while (waited < STOP_TIMEOUT_MS) {
        if (!QueryServiceStatus(svc, &status)) return 0;
        if (status.dwCurrentState == SERVICE_STOPPED) return 1;
        Sleep(STOP_POLL_MS);
        waited += STOP_POLL_MS;
    }
    return 0;
}

static int stop_service_handle(SC_HANDLE scm, const char *service, int depth);

/* stop_dependents -- stop the running services that depend on svc, up to
 * depth levels down: Stop-Service's -Force, since the SCM refuses to stop a
 * service whose dependents still run. */
static void stop_dependents(SC_HANDLE scm, SC_HANDLE svc, const char *service,
                            int depth) {
    ENUM_SERVICE_STATUSA *deps;
    /* A union, not a byte array: EnumDependentServices writes structs into
     * the front and their name strings into the tail, so the storage must be
     * aligned for the struct. */
    union {
        ENUM_SERVICE_STATUSA aligned;
        BYTE raw[8192];
    } buf;
    DWORD needed = 0;
    DWORD returned = 0;
    DWORD i;

    if (depth <= 0) return;
    if (EnumDependentServicesA(svc, SERVICE_ACTIVE, &buf.aligned,
                               (DWORD)sizeof(buf), &needed, &returned)) {
        deps = &buf.aligned;
        for (i = 0; i < returned; i++) {
            osr_infof("services: stopping %s first (%s depends on it)",
                      deps[i].lpServiceName, service);
            stop_service_handle(scm, deps[i].lpServiceName, depth - 1);
        }
        return;
    }
    if (GetLastError() == ERROR_MORE_DATA) {
        /* Nothing in the tables comes near the buffer, so no heap chase;
         * but say so rather than silently stopping only some of them. */
        osr_warnf("services: %s has more dependents than can be listed at once "
                  "-- stopping it may fail",
                  service);
    }
}

/* stop_service_handle -- osr_wintweak_stop_service on an open SCM, with
 * depth levels of dependents still to stop. */
static int stop_service_handle(SC_HANDLE scm, const char *service, int depth) {
    /* Over 40 lines: each SCM call reports its own failure. */
    SC_HANDLE svc;
    SERVICE_STATUS status;
    DWORD err;

    svc = OpenServiceA(scm, service,
                       SERVICE_STOP | SERVICE_QUERY_STATUS
                           | SERVICE_ENUMERATE_DEPENDENTS);
    if (svc == NULL) {
        err = GetLastError();
        if (service_missing(err)) {
            osr_infof("services: %s is not present on this system -- skipped",
                      service);
            return 1;
        }
        osr_warnf("services: cannot open %s (error %lu)", service,
                  (unsigned long)err);
        denied_hint(err, "services");
        return 0;
    }

    if (!QueryServiceStatus(svc, &status)) {
        osr_warnf("services: cannot query %s (error %lu)", service,
                  (unsigned long)GetLastError());
        CloseServiceHandle(svc);
        return 0;
    }
    if (status.dwCurrentState == SERVICE_STOPPED) {
        CloseServiceHandle(svc);
        return 1;
    }

    stop_dependents(scm, svc, service, depth);

    if (!ControlService(svc, SERVICE_CONTROL_STOP, &status)) {
        err = GetLastError();
        CloseServiceHandle(svc);
        /* Stopped between the query and the control call: a success. */
        if (err == ERROR_SERVICE_NOT_ACTIVE) return 1;
        osr_warnf("services: cannot stop %s (error %lu)", service,
                  (unsigned long)err);
        denied_hint(err, "services");
        return 0;
    }

    if (!wait_for_stopped(svc)) {
        osr_warnf("services: %s did not stop within %d seconds", service,
                  STOP_TIMEOUT_MS / 1000);
        CloseServiceHandle(svc);
        return 0;
    }
    CloseServiceHandle(svc);
    return 1;
}

int osr_wintweak_stop_service(const char *service) {
    SC_HANDLE scm;
    int ok;

    scm = open_scm(SC_MANAGER_CONNECT);
    if (scm == NULL) return 0;
    ok = stop_service_handle(scm, service, DEPENDENT_DEPTH);
    CloseServiceHandle(scm);
    return ok;
}

int osr_wintweak_set_service_start(const char *service,
                                   osr_wintweak_start start) {
    /* Over 40 lines: each SCM call reports its own failure. */
    SC_HANDLE scm;
    SC_HANDLE svc;
    DWORD start_type;
    DWORD err;
    int ok;

    if (start == OSR_WINTWEAK_START_KEEP) return 1;
    if (start == OSR_WINTWEAK_START_AUTOMATIC)
        start_type = SERVICE_AUTO_START;
    else if (start == OSR_WINTWEAK_START_MANUAL)
        start_type = SERVICE_DEMAND_START;
    else
        start_type = SERVICE_DISABLED;

    scm = open_scm(SC_MANAGER_CONNECT);
    if (scm == NULL) return 0;

    svc = OpenServiceA(scm, service, SERVICE_CHANGE_CONFIG);
    if (svc == NULL) {
        err = GetLastError();
        CloseServiceHandle(scm);
        if (service_missing(err)) {
            osr_infof("services: %s is not present on this system -- skipped",
                      service);
            return 1;
        }
        osr_warnf("services: cannot open %s for config (error %lu)", service,
                  (unsigned long)err);
        denied_hint(err, "services");
        return 0;
    }

    /* SERVICE_NO_CHANGE everywhere but the start type: this is a
     * Set-Service -StartupType, not a reconfiguration. */
    ok = ChangeServiceConfigA(svc, SERVICE_NO_CHANGE, start_type,
                              SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL,
                              NULL, NULL)
         != FALSE;
    if (!ok) {
        err = GetLastError();
        osr_warnf("services: cannot set %s start type (error %lu)", service,
                  (unsigned long)err);
        denied_hint(err, "services");
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

static int remove_entry(const char *path, DWORD attrs);

/* remove_children -- remove_entry for everything inside the directory path.
 * 1 when every entry went. */
static int remove_children(const char *path) {
    char pattern[1024];
    char child[1024];
    WIN32_FIND_DATAA find;
    HANDLE h;
    int ok = 1;

    if (strlen(path) + 3 >= sizeof(pattern)) return 0;
    strcpy(pattern, path);
    strcat(pattern, "\\*");

    h = FindFirstFileA(pattern, &find);
    if (h == INVALID_HANDLE_VALUE) return 1;
    do {
        if (strcmp(find.cFileName, ".") == 0
            || strcmp(find.cFileName, "..") == 0)
            continue;
        if (strlen(path) + 1 + strlen(find.cFileName) >= sizeof(child)) {
            ok = 0;
            continue;
        }
        strcpy(child, path);
        strcat(child, "\\");
        strcat(child, find.cFileName);
        if (!remove_entry(child, find.dwFileAttributes)) ok = 0;
    } while (FindNextFileA(h, &find));
    FindClose(h);
    return ok;
}

/* remove_entry -- delete path, whose attributes are attrs, clearing
 * read-only first (what -Force means). A directory goes with its contents; a
 * reparse point goes as the link itself, never the tree it points at. 1 on
 * success. */
static int remove_entry(const char *path, DWORD attrs) {
    int ok = 1;

    if (attrs & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileA(path) != FALSE;
    if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) ok = remove_children(path);
    if (!RemoveDirectoryA(path)) ok = 0;
    return ok;
}

/* remove_tree -- Remove-Item -Recurse -Force on path; a path that is already
 * gone is success. */
static int remove_tree(const char *path) {
    DWORD attrs = GetFileAttributesA(path);

    if (attrs == INVALID_FILE_ATTRIBUTES) return 1;
    return remove_entry(path, attrs);
}

int osr_wintweak_purge_path(const char *path_spec) {
    char expanded[1024];
    DWORD n;

    if (path_spec == NULL || path_spec[0] == '\0') return 1;

    n = ExpandEnvironmentStringsA(path_spec, expanded, (DWORD)sizeof(expanded));
    if (n == 0 || n > sizeof(expanded)) {
        osr_warnf("purge: cannot expand '%s'", path_spec);
        return 0;
    }
    if (GetFileAttributesA(expanded) == INVALID_FILE_ATTRIBUTES) return 1;

    if (!remove_tree(expanded)) {
        /* Common, and only a warning: Windows keeps handles open on some of
         * these caches while the service shuts down. */
        osr_warnf("purge: %s could not be fully removed (files still in use?)",
                  expanded);
        return 0;
    }
    osr_successf("purged %s", expanded);
    return 1;
}

int osr_wintweak_apply_reg(const osr_wintweak_reg *rows, unsigned long count) {
    unsigned long i;
    int all_ok = 1;

    for (i = 0; i < count; i++) {
        if (!rows[i].enabled) continue;
        if (osr_wintweak_set_dword(rows[i].key, rows[i].name, rows[i].value)) {
            osr_successf("%s = %lu (%s)", rows[i].name, rows[i].value,
                         rows[i].note);
        } else {
            osr_warnf("%s: not applied", rows[i].name);
            all_ok = 0;
        }
    }
    return all_ok;
}

int osr_wintweak_apply_services(const osr_wintweak_service *rows,
                                unsigned long count) {
    unsigned long i;
    int all_ok = 1;

    for (i = 0; i < count; i++) {
        int ok = 1;
        if (!rows[i].enabled) continue;

        osr_infof("service %s: %s", rows[i].service, rows[i].note);

        /* Stop before the purge: a running service holds its cache open. */
        if (rows[i].stop && !osr_wintweak_stop_service(rows[i].service)) ok = 0;
        if (rows[i].purge != NULL && !osr_wintweak_purge_path(rows[i].purge))
            ok = 0;
        if (!osr_wintweak_set_service_start(rows[i].service, rows[i].start))
            ok = 0;

        if (ok) {
            osr_successf("%s: %s%s", rows[i].service,
                         rows[i].stop ? "stopped, " : "",
                         osr_wintweak_start_name(rows[i].start));
        } else {
            osr_warnf("%s: not fully applied", rows[i].service);
            all_ok = 0;
        }
    }
    return all_ok;
}

#endif /* _WIN32 */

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
 * skipped (service_missing above).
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
