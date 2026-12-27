/* lib/wintweak.c -- the verbs of lib/wintweak.h.
 *
 * C89, and C89 + Win32.
 */
#include "wintweak.h"
#include "ui.h"

#include <stddef.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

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

/* --- the scripts ---------------------------------------------------------- */

#define UNINSTALL "\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"

void osr_wintweak_apps_script(Str *out, const osr_wintweak_app *apps) {
    /* The image first: a package still in it comes back at the next sign-in
     * of an account that never had it. */
    static const char *const body[] = {
        "){try{$image|Where-Object{$_.DisplayName -eq $n}|",
        "Remove-AppxProvisionedPackage -Online|Out-Null;",
        "Get-AppxPackage -AllUsers -Name $n|Remove-AppxPackage -AllUsers;",
        "if(Get-AppxPackage -AllUsers -Name $n|Where-Object{",
        "$_.PackageUserInformation.InstallState -contains 'Installed'}){",
        "throw 'still installed'}",
        "}catch{$bad=1;Write-Output ($n+': '+$_)}}exit $bad",
        NULL
    };
    size_t i;

    str_addz(out, "$bad=0;$image=@(Get-AppxProvisionedPackage -Online);"
                  "foreach($n in ");
    for (i = 0; apps[i].name != NULL; i++)
        str_addzz(out, i > 0 ? ",'" : "'", apps[i].name, "'",
                  (const char *)NULL);
    str_addlines(out, body);
}

void osr_wintweak_restore_script(Str *out, const osr_wintweak_app *apps) {
    static const char *const body[] = {
        "){$n,$id=$a.Split('=');if(Get-AppxPackage -Name $n){continue};",
        "winget install --id $id --source msstore --accept-source-agreements ",
        "--accept-package-agreements --disable-interactivity;",
        "if(-not(Get-AppxPackage -Name $n)){",
        "$bad=1;Write-Output ($n+': not installed')}}exit $bad",
        NULL
    };
    const char *sep = "'";
    size_t i;

    str_addz(out, "$bad=0;foreach($a in ");
    for (i = 0; apps[i].name != NULL; i++) {
        if (apps[i].store_id == NULL) continue;
        str_addzz(out, sep, apps[i].name, "=", apps[i].store_id, "'",
                  (const char *)NULL);
        sep = ",'";
    }
    str_addlines(out, body);
}

void osr_wintweak_uninstall_script(Str *out, const char *key,
                                   const char *args) {
    str_addzz(out, "$keys=@('HKLM:\\Software" UNINSTALL, key,
              "','HKLM:\\Software\\WOW6432Node" UNINSTALL, key,
              "','HKCU:\\Software" UNINSTALL, key, "')|", (const char *)NULL);

    /* The key is polled, not the process: an uninstaller hands over to a copy
     * of itself, and Chromium's returns non-zero for success. */
    str_addzz(out,
              "Where-Object{Test-Path $_};foreach($k in $keys){"
              "if((Get-ItemProperty $k).UninstallString -notmatch "
              "'^\\W*(.+?\\.exe).?\\s*(.*)$'){throw 'no uninstaller'};"
              "Start-Process $matches[1] ($matches[2]+' ",
              args, "');", (const char *)NULL);
    str_addz(out, "for($i=0;$i -lt 180 -and (Test-Path $k);$i++){"
                  "Start-Sleep 1};"
                  "if(Test-Path $k){throw 'still installed'}}");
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

int osr_wintweak_delete_value(const char *key_spec, const char *name) {
    osr_wintweak_hive hive;
    char subkey[512];
    HKEY key;
    LONG rc;

    if (!osr_wintweak_split_key(key_spec, &hive, subkey, sizeof(subkey))) {
        osr_warnf("registry: unusable key path '%s'", key_spec);
        return 0;
    }
    rc = RegOpenKeyExA(hive_handle(hive), subkey, 0, KEY_SET_VALUE, &key);
    if (rc == ERROR_SUCCESS) {
        rc = RegDeleteValueA(key, name);
        RegCloseKey(key);
    }
    if (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND) return 1;

    osr_warnf("registry: cannot delete %s\\%s\\%s (error %lu)",
              osr_wintweak_hive_name(hive), subkey, name, (unsigned long)rc);
    denied_hint((DWORD)rc, "registry");
    return 0;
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

int osr_wintweak_start_service(const char *service) {
    SC_HANDLE scm = open_scm(SC_MANAGER_CONNECT);
    SC_HANDLE svc;
    DWORD err = ERROR_SUCCESS;

    if (scm == NULL) return 0;
    svc = OpenServiceA(scm, service, SERVICE_START);
    if (svc == NULL || !StartServiceA(svc, 0, NULL)) err = GetLastError();
    if (svc != NULL) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (err == ERROR_SUCCESS || err == ERROR_SERVICE_ALREADY_RUNNING
        || service_missing(err))
        return 1;

    osr_warnf("services: cannot start %s (error %lu)", service,
              (unsigned long)err);
    denied_hint(err, "services");
    return 0;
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

int osr_wintweak_clear_reg(const osr_wintweak_reg *rows, unsigned long count) {
    unsigned long i;
    int all_ok = 1;

    for (i = 0; i < count; i++) {
        if (!rows[i].enabled) continue;
        if (osr_wintweak_delete_value(rows[i].key, rows[i].name))
            osr_successf("%s: back to the default", rows[i].name);
        else
            all_ok = 0;
    }
    return all_ok;
}

int osr_wintweak_disable_service(const char *service, const char *note) {
    osr_wintweak_service row;

    row.service = service;
    row.stop = 1;
    row.start = OSR_WINTWEAK_START_DISABLED;
    row.purge = NULL;
    row.enabled = 1;
    row.note = note;
    return osr_wintweak_apply_services(&row, 1);
}

int osr_wintweak_enable_service(const char *service, const char *note) {
    osr_infof("service %s: %s", service, note);
    if (!osr_wintweak_set_service_start(service, OSR_WINTWEAK_START_AUTOMATIC)
        || !osr_wintweak_start_service(service))
        return 0;
    osr_successf("%s: Automatic, started", service);
    return 1;
}

/* PS_OPEN -- every script's first line. The module path is reset because a
 * child of PowerShell 7 inherits one whose modules Windows PowerShell cannot
 * load. */
#define PS_OPEN                                                \
    "$ErrorActionPreference='Stop';"                           \
    "$ProgressPreference='SilentlyContinue';"                  \
    "$env:PSModulePath=[Environment]::GetEnvironmentVariable(" \
    "'PSModulePath','Machine');"

int osr_wintweak_run_ps(const char *desc, const char *script) {
    Str cmd;
    int ok;

    str_init(&cmd);
    str_setz(&cmd,
             "powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass "
             "-Command \"" PS_OPEN,
             script, "\"", (const char *)NULL);
    ok = osr_run_step_cmd(desc, str_text(&cmd)) == 0;
    str_free(&cmd);
    return ok;
}

int osr_wintweak_remove_apps(const char *desc, const osr_wintweak_app *apps) {
    Str script;
    int ok;

    str_init(&script);
    osr_wintweak_apps_script(&script, apps);
    ok = osr_wintweak_run_ps(desc, str_text(&script));
    str_free(&script);
    return ok;
}

int osr_wintweak_restore_apps(const char *desc, const osr_wintweak_app *apps) {
    Str script;
    int ok;

    str_init(&script);
    osr_wintweak_restore_script(&script, apps);
    ok = osr_wintweak_run_ps(desc, str_text(&script));
    str_free(&script);
    return ok;
}

int osr_wintweak_uninstall(const char *desc, const char *key,
                           const char *args) {
    Str script;
    int ok;

    str_init(&script);
    osr_wintweak_uninstall_script(&script, key, args);
    ok = osr_wintweak_run_ps(desc, str_text(&script));
    str_free(&script);
    return ok;
}

#endif /* _WIN32 */
