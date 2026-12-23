/* lib/build_win.c -- the Windows builders, and the toolkit under them.
 *
 * Everything here writes under %LOCALAPPDATA%\osr and changes PATH in HKCU,
 * so a builder needs no elevation unless it runs a system-wide installer
 * (osr_run_installer) and says so in the registry. Every path and command is
 * composed with bounded joins rather than sprintf: a truncated path is a
 * command that acts on the wrong file.
 *
 * A builder is static and reached through bld_win, the table at the bottom,
 * which lib/build.c searches.
 *
 * C89 + Win32.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "archive.h"
#include "buildkit.h"
#include "elevate.h"
#include "fetch.h"
#include "module.h"
#include "ui.h"

/* join_bounded -- the NULL-terminated pieces concatenated into dst; 0 and an
 * empty dst when they do not fit. */
static int join_bounded(char *dst, unsigned long dst_sz, const char *first,
                        ...) {
    va_list ap;
    const char *piece;
    unsigned long len;

    dst[0] = '\0';
    len = 0;

    va_start(ap, first);
    for (piece = first; piece != NULL; piece = va_arg(ap, const char *)) {
        unsigned long piece_len = (unsigned long)strlen(piece);
        if (len + piece_len >= dst_sz) {
            va_end(ap);
            dst[0] = '\0';
            return 0;
        }
        memcpy(dst + len, piece, piece_len + 1);
        len += piece_len;
    }
    va_end(ap);

    return 1;
}

/* appdata_dir -- %LOCALAPPDATA%\osr\<sub>\<name> into out (USERPROFILE's
 * AppData\Local when LOCALAPPDATA is unset); 0 when it cannot be composed.
 * Per-user by construction: no Program Files, no HKLM, no admin. */
static int appdata_dir(const char *sub, const char *name, char *out,
                       unsigned long out_sz) {
    char base[MAX_PATH];

    if (GetEnvironmentVariableA("LOCALAPPDATA", base, (DWORD)sizeof(base))
        == 0) {
        if (GetEnvironmentVariableA("USERPROFILE", base, (DWORD)sizeof(base))
            == 0)
            return 0;
        if (!osr_append_bounded(base, sizeof(base), "\\AppData\\Local"))
            return 0;
    }
    return join_bounded(out, out_sz, base, "\\osr\\", sub, "\\", name,
                        (const char *)NULL);
}

int osr_bin_dir(const char *name, char *out, unsigned long out_sz) {
    return appdata_dir("bin", name, out, out_sz);
}

int osr_src_dir(const char *name, char *out, unsigned long out_sz) {
    return appdata_dir("src", name, out, out_sz);
}

int osr_artifact_url(const char *source, char *url_out, unsigned long url_sz) {
    /* Over 40 lines: split the gh: source, query the API, pick the asset. */
    char api[300];
    char repo[200];
    const char *pattern;
    const char *sep;
    char *json;
    unsigned long json_len;
    int ok;

    if (strncmp(source, "gh:", 3) != 0)
        return osr_copy_bounded(url_out, url_sz, source);

    sep = strchr(source + 3, ':');
    if (sep == NULL) {
        osr_warnf("source '%s' is missing its asset pattern", source);
        return 0;
    }
    if ((unsigned long)(sep - (source + 3)) >= sizeof(repo)) return 0;
    memcpy(repo, source + 3, (unsigned long)(sep - (source + 3)));
    repo[sep - (source + 3)] = '\0';
    pattern = sep + 1;

    if (!join_bounded(api, sizeof(api), "https://api.github.com/repos/", repo,
                      "/releases/latest", (const char *)NULL))
        return 0;

    json = NULL;
    json_len = 0;
    if (osr_fetch_to_buffer(api, &json, &json_len) != OSR_NET_OK
        || json == NULL) {
        osr_warnf("could not reach %s to find the latest release", api);
        return 0;
    }

    ok = osr_pick_release_asset(json, pattern, url_out, url_sz);
    free(json);

    if (!ok)
        osr_warnf("no asset matching '%s' in the latest %s release", pattern,
                  repo);
    return ok;
}

int osr_fetch_artifact(const char *url, char *path_out, unsigned long path_sz) {
    char temp_dir[MAX_PATH];
    char filename[MAX_PATH];

    osr_url_filename(url, filename, sizeof(filename));
    if (filename[0] == '\0') {
        osr_warnf("nothing to download -- no filename in %s", url);
        return 0;
    }

    if (GetTempPathA((DWORD)sizeof(temp_dir), temp_dir) == 0) return 0;
    if (!join_bounded(path_out, path_sz, temp_dir, filename,
                      (const char *)NULL))
        return 0;

    if (osr_download(url, path_out) != OSR_NET_OK) {
        osr_warnf("download failed: %s", url);
        return 0;
    }
    return 1;
}

int osr_unzip(const char *archive, const char *dest_dir) {
    char cmd[1600];
    char desc[300];
    OsrExtract ex;

    /* Expand-Archive on PowerShell 5+, else Shell.Application, in one
     * command so a single step covers both. */
    if (!join_bounded(cmd, sizeof(cmd),
                      "powershell -NoProfile -ExecutionPolicy Bypass -Command "
                      "\"$ErrorActionPreference='Stop'; "
                      "New-Item -ItemType Directory -Force -Path '",
                      dest_dir,
                      "' | Out-Null; try { Expand-Archive -LiteralPath '",
                      archive, "' -DestinationPath '", dest_dir,
                      "' -Force } catch { $s = New-Object -ComObject "
                      "Shell.Application; $s.NameSpace('",
                      dest_dir, "').CopyHere($s.NameSpace('", archive,
                      "').Items(), 16) }\"", (const char *)NULL))
        return 0;

    (void)join_bounded(desc, sizeof(desc), "extracting ", osr_basename(archive),
                       (const char *)NULL);
    if (osr_run_step_cmd(desc, cmd) == 0) return 1;

    /* Windows XP with no PowerShell, whose Shell.Application refuses a .zip
     * it did not write: lib/archive.c carries its own zip reader. */
    osr_extract_init(&ex);
    ex.archive = archive;
    ex.dest_dir = dest_dir;
    ex.allow_system = 0;
    return osr_extract(&ex);
}

int osr_find_exe_dir(const char *root, const char *exe_name, int depth,
                     char *out, unsigned long out_sz) {
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char pattern[MAX_PATH];
    char child[MAX_PATH];
    int found;

    if (depth < 0) return 0;
    if (!join_bounded(pattern, sizeof(pattern), root, "\\*",
                      (const char *)NULL))
        return 0;

    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;

    found = 0;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (!join_bounded(child, sizeof(child), root, "\\", fd.cFileName,
                          (const char *)NULL))
            continue;

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (osr_find_exe_dir(child, exe_name, depth - 1, out, out_sz)) {
                found = 1;
                break;
            }
        } else if (_stricmp(fd.cFileName, exe_name) == 0) {
            found = osr_copy_bounded(out, out_sz, root);
            break;
        }
    } while (FindNextFileA(h, &fd));

    FindClose(h);
    return found;
}

int osr_place_binary(const char *src_file, const char *dest_dir,
                     const char *exe_name) {
    char dest[MAX_PATH];

    if (!join_bounded(dest, sizeof(dest), dest_dir, "\\", exe_name,
                      (const char *)NULL))
        return 0;
    if (!osr_copy_file(src_file, dest)) {
        osr_warnf("failed to place %s", dest);
        return 0;
    }
    return 1;
}

/* path_contains -- is dir already one of the ';'-separated entries in
 * path_value? Case-insensitive, and a trailing backslash does not make an
 * entry different, so a re-run does not append a second copy. */
static int path_contains(const char *path_value, const char *dir) {
    const char *p = path_value;
    unsigned long dir_len = (unsigned long)strlen(dir);

    while (*p != '\0') {
        const char *end = strchr(p, ';');
        unsigned long len =
            (end != NULL) ? (unsigned long)(end - p) : (unsigned long)strlen(p);

        while (len > 0 && p[len - 1] == '\\') len--;
        if (len == dir_len && _strnicmp(p, dir, len) == 0) return 1;

        if (end == NULL) break;
        p = end + 1;
    }
    return 0;
}

void osr_add_to_path(const char *dir) {
    /* Over 40 lines: the registry value, then this process's copy. */
    HKEY key;
    DWORD type;
    DWORD len;
    char current[8192];
    char updated[8192];
    char process_path[16384];

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Environment", 0,
                      KEY_READ | KEY_SET_VALUE, &key)
        == ERROR_SUCCESS) {
        current[0] = '\0';
        type = REG_EXPAND_SZ;
        len = (DWORD)sizeof(current) - 1;

        if (RegQueryValueExA(key, "Path", NULL, &type, (BYTE *)current, &len)
            == ERROR_SUCCESS) {
            if (len >= sizeof(current)) len = (DWORD)sizeof(current) - 1;
            current[len] = '\0';
        } else {
            current[0] = '\0';
            type = REG_EXPAND_SZ;
        }
        if (type != REG_SZ && type != REG_EXPAND_SZ) type = REG_EXPAND_SZ;

        if (!path_contains(current, dir)
            && join_bounded(updated, sizeof(updated), current,
                            current[0] == '\0' ? "" : ";", dir,
                            (const char *)NULL)) {
            if (RegSetValueExA(key, "Path", 0, type, (const BYTE *)updated,
                               (DWORD)strlen(updated) + 1)
                == ERROR_SUCCESS) {
                /* Running shells keep the old PATH until told. */
                SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                                    (LPARAM) "Environment", SMTO_ABORTIFHUNG,
                                    1000, NULL);
            }
        }
        RegCloseKey(key);
    }

    if (GetEnvironmentVariableA("Path", process_path,
                                (DWORD)sizeof(process_path))
        > 0) {
        if (!path_contains(process_path, dir)
            && strlen(process_path) + 1 + strlen(dir) < sizeof(process_path)) {
            strcat(process_path, ";");
            strcat(process_path, dir);
            SetEnvironmentVariableA("Path", process_path);
        }
    }
}

int osr_run_user_installer(osr_artifact_kind kind, const char *file,
                           const char *args, const char *name) {
    char cmd[900];
    char desc[300];
    const char *sep = (args != NULL && args[0] != '\0') ? " " : "";
    int ok;

    if (args == NULL) args = "";
    if (kind == OSR_ARTIFACT_MSI) {
        /* /norestart: a package must never reboot the machine out from
         * under a rice that is still running. */
        ok = join_bounded(cmd, sizeof(cmd), "msiexec /i \"", file,
                          "\" /qn /norestart", sep, args, (const char *)NULL);
    } else {
        ok = join_bounded(cmd, sizeof(cmd), "\"", file, "\"", sep, args,
                          (const char *)NULL);
    }
    if (!ok) return 0;

    (void)join_bounded(desc, sizeof(desc), name,
                       ": running the vendor installer", (const char *)NULL);
    return osr_run_step_cmd(desc, cmd) == 0;
}

int osr_run_installer(osr_artifact_kind kind, const char *file,
                      const char *args, const char *name) {
    if (!osr_is_admin()
        && !osr_elevate_now("this package installs through a system-wide "
                            "installer, which needs Administrator rights.")) {
        osr_warnf("%s needs Administrator to run its installer -- skipped",
                  name);
        return 0;
    }
    return osr_run_user_installer(kind, file, args, name);
}

int osr_run_install_script(const char *url, const char *name) {
    char cmd[900];
    char desc[300];

    /* `irm <url> | iex` is what a vendor means by "paste this line into a
     * shell": fetch to stdout, pipe to the interpreter. */
    if (!join_bounded(
            cmd, sizeof(cmd),
            "powershell -NoProfile -ExecutionPolicy Bypass -Command \"irm ",
            url, " | iex\"", (const char *)NULL))
        return 0;

    (void)join_bounded(desc, sizeof(desc), name,
                       ": running the vendor install script",
                       (const char *)NULL);
    if (osr_run_step_cmd(desc, cmd) != 0) return 0;
    osr_pkg_refresh();
    return 1;
}

int osr_install_artifact(const char *spec, const char *name,
                         const char *test_command) {
    /* Over 40 lines: resolve, fetch, then one branch per artifact kind. */
    char source[600];
    char args[200];
    char url[600];
    char filename[MAX_PATH];
    char download_path[MAX_PATH];
    char dest_dir[MAX_PATH];
    char exe_dir[MAX_PATH];
    char exe_name[MAX_PATH];
    osr_artifact_kind kind;

    if (!osr_parse_artifact_spec(spec, &kind, args, sizeof(args), source,
                                 sizeof(source))) {
        osr_warnf("artifact spec for %s is malformed: %s", name, spec);
        return 0;
    }
    if (!osr_artifact_url(source, url, sizeof(url))) return 0;
    if (!osr_bin_dir(name, dest_dir, sizeof(dest_dir))) {
        osr_warnf("cannot determine %%LOCALAPPDATA%% -- no place to install %s",
                  name);
        return 0;
    }

    osr_infof("%s: fetching %s", name, url);
    if (!osr_fetch_artifact(url, download_path, sizeof(download_path)))
        return 0;

    osr_url_filename(url, filename, sizeof(filename));
    if (!join_bounded(exe_name, sizeof(exe_name), test_command, ".exe",
                      (const char *)NULL))
        return 0;

    /* For a gh: source only the downloaded file's name can tell the kind. */
    if (kind == OSR_ARTIFACT_AUTO) kind = osr_artifact_kind_of_file(filename);
    if (kind == OSR_ARTIFACT_AUTO) {
        osr_warnf(
            "%s: downloaded '%s', whose kind is not recognised -- name it "
            "explicitly (zip:/exe:/msi:/setup,<switches>:)",
            name, filename);
        return 0;
    }

    if (kind == OSR_ARTIFACT_MSI || kind == OSR_ARTIFACT_SETUP) {
        /* A vendor installer decides its own layout: nothing to place. */
        if (!osr_run_installer(kind, download_path, args, name)) return 0;

        osr_pkg_refresh();
        if (osr_have_cmd(test_command)) return 1;

        osr_warnf(
            "%s: the installer reported success but '%s' is not on PATH yet -- "
            "open a new shell",
            name, test_command);
        return 1;
    }

    if (kind == OSR_ARTIFACT_ZIP) {
        if (!osr_unzip(download_path, dest_dir)) {
            osr_warnf("could not extract %s", filename);
            return 0;
        }
        if (!osr_find_exe_dir(dest_dir, exe_name, 3, exe_dir,
                              sizeof(exe_dir))) {
            osr_warnf("%s not found anywhere in %s", exe_name, filename);
            return 0;
        }
    } else {
        /* A portable .exe is named for the build (posh-windows-amd64.exe),
         * so it is placed under the command's name. */
        if (!osr_place_binary(download_path, dest_dir, exe_name)) return 0;
        strcpy(exe_dir, dest_dir);
    }

    osr_add_to_path(exe_dir);

    if (osr_have_cmd(test_command)) return 1;

    osr_warnf("%s was placed in %s but '%s' still does not resolve", name,
              exe_dir, test_command);
    return 0;
}

/* wezterm_prepare_source -- a buildable checkout in src: a fresh clone with
 * submodules, or the one a failed build kept, which a retry resumes. 1 on
 * success; warns and returns 0 on failure. */
static int wezterm_prepare_source(const char *src) {
    char cmd[OSR_CMD_MAX];
    char marker[OSR_PATH_MAX];

    if (!join_bounded(marker, sizeof(marker), src, "\\Cargo.toml",
                      (const char *)NULL))
        return 0;

    if (file_exists(marker)) {
        osr_infof(
            "reusing the existing wezterm checkout (%s) -- rebuild is incremental",
            src);
    } else {
        /* --branch=main as upstream documents; the submodules are vendored
         * deps, not optional. */
        if (!join_bounded(cmd, sizeof(cmd),
                          "git clone --depth=1 --branch=main --recursive "
                          "https://github.com/wezterm/wezterm.git \"",
                          src, "\"", (const char *)NULL))
            return 0;
        if (osr_run_step_cmd("cloning wezterm", cmd) != 0) {
            osr_warnf("failed to clone wezterm");
            return 0;
        }
    }

    /* Also for a reused checkout: a clone interrupted in its submodules
     * looks complete but will not build. */
    if (!join_bounded(cmd, sizeof(cmd), "git -C \"", src,
                      "\" submodule update --init --recursive",
                      (const char *)NULL))
        return 0;
    if (osr_run_step_cmd("wezterm submodules", cmd) != 0) {
        osr_warnf("wezterm submodule checkout failed");
        return 0;
    }

    return 1;
}

/* provide_wezterm -- build WezTerm from source with cargo, the same recipe
 * as the POSIX builder of that name, for arm64, where upstream publishes no
 * build (windows.map sends x86_64 to winget). Its prerequisites come through
 * the map: git, the MSVC Rust toolchain upstream requires, and Strawberry
 * Perl for OpenSSL's build. */
static int provide_wezterm(void) {
    /* Over 40 lines: prerequisites, checkout, build, then placement. */
    /* All three: wezterm.exe alone would look installed and not work. */
    static const char *const binaries[3] = { "wezterm.exe", "wezterm-gui.exe",
                                             "wezterm-mux-server.exe" };
    char src[OSR_PATH_MAX];
    char bin_dir[OSR_PATH_MAX];
    char built[OSR_PATH_MAX];
    char cmd[OSR_CMD_MAX];
    unsigned long i;
    int placed;

    /* cargo, not rustup, is what the build needs on PATH. */
    if (!osr_pkg_need("git", "git")) {
        osr_warnf("wezterm needs git to fetch its source");
        return 0;
    }
    if (!osr_pkg_need("rustup", "cargo")) {
        osr_warnf("wezterm needs the Rust toolchain (rustup) to build");
        return 0;
    }
    if (!osr_pkg_need("strawberryperl", "perl")) {
        osr_warnf("wezterm needs Strawberry Perl to build OpenSSL");
        return 0;
    }

    if (!osr_src_dir("wezterm", src, sizeof(src))) return 0;
    if (!osr_bin_dir("wezterm", bin_dir, sizeof(bin_dir))) return 0;

    if (!wezterm_prepare_source(src)) return 0;

    if (!join_bounded(cmd, sizeof(cmd),
                      "cargo build --release --manifest-path \"", src,
                      "\\Cargo.toml\"", (const char *)NULL))
        return 0;
    if (osr_run_step_cmd("compiling wezterm (this takes a while)", cmd) != 0) {
        osr_warnf(
            "wezterm build failed (checkout kept at %s -- rerun to resume)",
            src);
        return 0;
    }

    placed = 0;
    for (i = 0; i < 3; i++) {
        if (!join_bounded(built, sizeof(built), src, "\\target\\release\\",
                          binaries[i], (const char *)NULL))
            continue;
        if (!file_exists(built)) continue;
        if (osr_place_binary(built, bin_dir, binaries[i])) placed++;
    }

    if (placed == 0) {
        osr_warnf(
            "wezterm compiled but no binaries turned up in %s\\target\\release "
            "(checkout kept -- rerun to resume)",
            src);
        return 0;
    }

    osr_add_to_path(bin_dir);

    if (!osr_have_cmd("wezterm")) {
        osr_warnf(
            "wezterm was built into %s but 'wezterm' still does not resolve",
            bin_dir);
        return 0;
    }

    if (join_bounded(cmd, sizeof(cmd), "rmdir /s /q \"", src, "\"",
                     (const char *)NULL)) {
        osr_run_step_cmd("removing the wezterm build tree", cmd);
    }

    osr_successf("  %-14s built from source (%d binaries)", "wezterm", placed);
    return 1;
}

/* --- the registry ---------------------------------------------------- */

const Builder bld_win[] = { { "provide_wezterm", provide_wezterm, 0, 0 },
                            { NULL, NULL, 0, 0 } };
