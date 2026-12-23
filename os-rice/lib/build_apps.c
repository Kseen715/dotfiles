/* lib/build_apps.c -- desktop apps installed from their GitHub releases, on
 * both systems. Which app, from where and under what asset names is the
 * OSR_RELEASE row of its module (lib/module.h); how is here.
 *
 * Such a vendor runs no package repository, so the release is the route and a
 * rerun is the update: the installed version is compared with the newest
 * release.
 *
 *   RELEASE_PACKAGE  .deb, .rpm or Arch package through the system's manager,
 *                    else the tarball into /usr/local
 *   RELEASE_SCRIPT   the tarball's own install.sh, into ~/.local
 *   Windows          the MSI or setup .exe, whichever the asset is
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "buildkit.h"
#include "cmds.h"
#include "fetch.h"
#include "module.h"

/* Release -- one OSR_RELEASE row. */
typedef enum { RELEASE_PACKAGE, RELEASE_SCRIPT } ReleaseHow;
typedef struct {
    const char *app;
    const char *title;
    const char *repo;
    const char *deps;
    const char *posix_asset;
    const char *win_asset;
    ReleaseHow how;
} Release;

/* asset_name -- the asset pattern with {version}, {arch} and {pkg} filled
 * in. */
static void asset_name(Str *out, const char *pattern, const char *version,
                       const char *arch, const char *pkg) {
    const char *p = pattern;

    while (*p != '\0') {
        const char *with = NULL;
        if (strncmp(p, "{version}", 9) == 0) with = version;
        if (strncmp(p, "{arch}", 6) == 0) with = arch;
        if (strncmp(p, "{pkg}", 5) == 0) with = pkg;
        if (with != NULL) {
            str_addz(out, with);
            p = strchr(p, '}') + 1;
        } else {
            str_addc(out, *p++);
        }
    }
}

#ifndef _WIN32

/* release_arch -- this machine's arch as an asset names it. Dies where there
 * is no build: another arch, or a musl system. */
static const char *release_arch(const char *title) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    const char *arch = bld_arch_map(names, title);

    if (!bld_has_glibc())
        osr_die("%s publishes glibc builds only, which do not run here", title);
    return arch;
}

/* tarball_into_local -- the release tarball at url, whose top directory is
 * stem, into /usr/local: it holds bin/ and share/, so it is laid over the
 * prefix. */
static void tarball_into_local(const char *url, const char *stem,
                               const char *title) {
    char *mime[] = { (char *)"update-mime-database",
                     (char *)"/usr/local/share/mime", NULL };
    char *argv[6];
    Str tmp, bin, share;
    int rc;

    str_initv(&tmp, &bin, &share, (Str *)NULL);
    bld_fetch_unpack(&tmp, url);
    str_setz(&bin, str_text(&tmp), "/", stem, "/bin", (const char *)NULL);
    str_setz(&share, str_text(&tmp), "/", stem, "/share", (const char *)NULL);

    /* -f: a running app's binary cannot be overwritten, only replaced. */
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-Rf";
    argv[2] = bin.p;
    argv[3] = share.p;
    argv[4] = (char *)"/usr/local/";
    argv[5] = NULL;
    rc = osr_run_root(argv);
    bld_rm_rf(str_text(&tmp));
    str_freev(&tmp, &bin, &share, (Str *)NULL);
    if (rc != 0) osr_die("failed to install %s into /usr/local", title);

    bld_refresh_desktop_db(LOCAL_APPS_DIR);
    if (osr_have_cmd(mime[0])) (void)osr_run_root_quiet(mime);
}

/* tarball_run_installer -- the release tarball at url, whose top directory is
 * stem, through its own install.sh, run as the user: it writes ~/.local
 * only. */
static void tarball_run_installer(const char *url, const char *stem,
                                  const char *title) {
    Str tmp, script;
    char *argv[3];
    int rc;

    str_initv(&tmp, &script, (Str *)NULL);
    bld_fetch_unpack(&tmp, url);
    (void)osr_chown_r(osr_mod_user(), str_text(&tmp));
    str_setz(&script, str_text(&tmp), "/", stem, "/install.sh",
             (const char *)NULL);

    argv[0] = (char *)"bash";
    argv[1] = script.p;
    argv[2] = NULL;
    rc = osr_run_user(argv);
    bld_rm_rf(str_text(&tmp));
    str_freev(&tmp, &script, (Str *)NULL);
    if (rc != 0) osr_die("%s's installer failed", title);
}

/* package_suffix -- what this system's manager installs, ".tar.gz" when it is
 * one the vendors build no package for. */
static const char *package_suffix(void) {
    const char *mgr = osr_mod_pkg();

    if (strcmp(mgr, "apt") == 0) return ".deb";
    if (strcmp(mgr, "dnf") == 0) return ".rpm";
    if (strcmp(mgr, "pacman") == 0) return ".pkg.tar.zst";
    return ".tar.gz";
}

/* install_asset -- fetch the asset of release tag and install it. */
static void install_asset(const Release *r, const Str *tag, const char *arch) {
    static const char tarball[] = ".tar.gz";
    const char *deps[2];
    size_t cut;
    Str file, stem, url;

    str_initv(&file, &stem, &url, (Str *)NULL);
    asset_name(&file, r->posix_asset, bld_tag_bare(tag), arch,
               package_suffix());
    bld_gh_asset(&url, r->repo, tag, str_text(&file));
    deps[0] = r->deps;
    deps[1] = NULL;
    bld_pkg(deps);

    cut = file.len - (sizeof(tarball) - 1);
    if (strcmp(str_text(&file) + cut, tarball) != 0) {
        (void)bld_install_local_pkg(url.p, file.p, r->title);
    } else {
        str_add(&stem, file.p, cut);
        if (r->how == RELEASE_SCRIPT)
            tarball_run_installer(url.p, str_text(&stem), r->title);
        else
            tarball_into_local(url.p, str_text(&stem), r->title);
    }
    str_freev(&file, &stem, &url, (Str *)NULL);
}

/* release_update -- install the newest release over version have ("" for
 * none). Returns 1 when it installed one, with its tag; a failed lookup keeps
 * an installed app. */
static int release_update(const Release *r, const char *arch, const Str *have,
                          Str *tag) {
    if (!osr_github_latest_quiet(tag, r->repo)) {
        if (have->len == 0)
            osr_die("failed to resolve the latest %s", r->title);
        osr_warnf("could not look up the latest %s - keeping %s", r->title,
                  have->p);
        return 0;
    }
    if (!bld_version_plan(r->title, str_text(have), bld_tag_bare(tag)))
        return 0;
    install_asset(r, tag, arch);
    return 1;
}

/* script_install -- install or upgrade a RELEASE_SCRIPT app. The installed
 * version is a stamp this writes, since such a binary need not report one;
 * after the app updates itself the stamp is stale and a rerun reinstalls
 * once. */
static void script_install(const Release *r, const char *arch) {
    Str binary, stamp, have, tag;

    str_initv(&binary, &stamp, &have, &tag, (Str *)NULL);
    str_setz(&binary, osr_mod_home(), "/.local/bin/", r->app,
             (const char *)NULL);
    str_setz(&stamp, osr_mod_home(), "/.local/share/", r->app, "/.osr-version",
             (const char *)NULL);
    if (access(binary.p, X_OK) == 0) bld_read_stamp(&have, stamp.p);

    if (release_update(r, arch, &have, &tag)) {
        str_setz(&have, bld_tag_bare(&tag), "\n", (const char *)NULL);
        (void)osr_write_user(stamp.p, have.p);
    }
    str_freev(&binary, &stamp, &have, &tag, (Str *)NULL);
}

/* package_version -- the installed version of a RELEASE_PACKAGE app: what
 * `<app>-cli` reports, however the app was installed, else the package
 * manager's answer for the package `<app>-package` maps to, without the
 * distro's revision. */
static void package_version(Str *have, const Release *r) {
    char *cut;
    Str cli, logical, package;

    str_initv(&cli, &logical, &package, (Str *)NULL);
    str_setz(&cli, r->app, "-cli", (const char *)NULL);
    if (!bld_tool_version(have, cli.p, "--version")) {
        str_setz(&logical, r->app, "-package", (const char *)NULL);
        osr_pkgmap_resolve(&package, str_text(&logical));
        osr_pkg_native_version(have, str_text(&package));
        cut = have->len > 0 ? strrchr(have->p, '-') : NULL;
        if (cut != NULL) {
            *cut = '\0';
            have->len = (size_t)(cut - have->p);
        }
    }
    str_freev(&cli, &logical, &package, (Str *)NULL);
}

/* release_install -- install or upgrade one app from its newest release. */
static int release_install(const Release *r) {
    const char *arch = release_arch(r->title);
    Str have, tag;

    if (r->how == RELEASE_SCRIPT) {
        script_install(r, arch);
        return 1;
    }
    str_initv(&have, &tag, (Str *)NULL);
    package_version(&have, r);
    (void)release_update(r, arch, &have, &tag);
    str_freev(&have, &tag, (Str *)NULL);
    return 1;
}

#else /* _WIN32 */

#define UNINSTALL_KEY "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"

/* Installer -- how a vendor's installer runs silently for this account alone,
 * and for every account. */
typedef struct {
    osr_artifact_kind kind;
    const char *user_args;
    const char *machine_args;
} Installer;

/* names_title -- does an installed program's display name say title? An MSI
 * registers the bare title, Inno Setup "<title> version <x.y.z>". */
static int names_title(const char *name, const char *title) {
    static const char inno[] = " version ";
    size_t n = strlen(title);

    return _strnicmp(name, title, n) == 0
           && (name[n] == '\0'
               || strncmp(name + n, inno, sizeof(inno) - 1) == 0);
}

/* installed_version -- the version of the program titled title in root's list
 * of installed programs, into have; 0 when it is not there. These
 * installers do not touch PATH, so this list is the one place that knows. */
static int installed_version(Str *have, HKEY root, const char *title) {
    HKEY list;
    char id[256], value[256];
    DWORD i;
    int found = 0;

    /* The 64-bit view: a 32-bit osr would otherwise read its own. */
    if (RegOpenKeyExA(root, UNINSTALL_KEY, 0, KEY_READ | KEY_WOW64_64KEY, &list)
        != ERROR_SUCCESS)
        return 0;
    for (i = 0;
         !found && RegEnumKeyA(list, i, id, (DWORD)sizeof(id)) == ERROR_SUCCESS;
         i++) {
        found = osr_reg_read_str(list, id, "DisplayName", value, sizeof(value))
                && names_title(value, title)
                && osr_reg_read_str(list, id, "DisplayVersion", value,
                                    sizeof(value));
    }
    RegCloseKey(list);
    if (found) str_setz(have, value, (const char *)NULL);
    return found;
}

/* installer_for -- how the asset installs, by its extension: Windows
 * Installer, or an Inno Setup .exe. */
static const Installer *installer_for(const char *asset) {
    static const Installer msi = { OSR_ARTIFACT_MSI, "", "ALLUSERS=1" };
    static const Installer inno = {
        OSR_ARTIFACT_SETUP,
        "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER",
        "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS"
    };

    return osr_artifact_kind_of_file(asset) == OSR_ARTIFACT_MSI ? &msi : &inno;
}

/* install_asset -- fetch the asset of release tag and run it: for this
 * account, which needs no Administrator, unless the program is already
 * installed for every account (machine), which is upgraded where it is. */
static int install_asset(const Release *r, const Str *tag, const char *arch,
                         int machine) {
    const Installer *how = installer_for(r->win_asset);
    char file[OSR_PATH_MAX];
    Str asset, url;
    int ok;

    str_initv(&asset, &url, (Str *)NULL);
    asset_name(&asset, r->win_asset, bld_tag_bare(tag), arch, "");
    bld_gh_asset(&url, r->repo, tag, str_text(&asset));
    ok = osr_fetch_artifact(url.p, file, sizeof(file));
    if (ok) {
        ok = machine ? osr_run_installer(how->kind, file, how->machine_args,
                                         r->title)
                     : osr_run_user_installer(how->kind, file, how->user_args,
                                              r->title);
        (void)DeleteFileA(file);
    }
    str_freev(&asset, &url, (Str *)NULL);
    return ok;
}

/* release_install -- install or upgrade one app from its newest release. An
 * asset with no {arch} in its name is for x86_64 alone. */
static int release_install(const Release *r) {
    const char *arch = env_str("OSR_ARCH", "");
    int arm = strcmp(arch, "arm64") == 0;
    int machine, ok = 1;
    Str have, tag;

    if (strcmp(arch, "x86_64") != 0
        && !(arm && strstr(r->win_asset, "{arch}") != NULL)) {
        osr_warnf("%s publishes no Windows build for %s", r->title, arch);
        return 0;
    }
    str_initv(&have, &tag, (Str *)NULL);
    machine = installed_version(&have, HKEY_LOCAL_MACHINE, r->title);
    if (!machine) (void)installed_version(&have, HKEY_CURRENT_USER, r->title);

    if (!osr_github_latest_quiet(&tag, r->repo)) {
        ok = have.len > 0;
        osr_warnf("could not look up the latest %s%s%s", r->title,
                  ok ? " - keeping " : "", str_text(&have));
    } else if (bld_version_plan(r->title, str_text(&have),
                                bld_tag_bare(&tag))) {
        ok = install_asset(r, &tag, arm ? "arm64" : "x64", machine);
    }
    str_freev(&have, &tag, (Str *)NULL);
    return ok;
}

#endif /* _WIN32 */

/* --- the registry ---------------------------------------------------- */

/* A builder takes no arguments, so each row becomes a function of its own. */
#undef OSR_MODULE
#undef OSR_RELEASE
#define OSR_MODULE(name, fn, systems, theme)
#define OSR_RELEASE(app, title, repo, deps, posix_asset, win_asset, how) \
    static int provide_##app(void) {                                     \
        static const Release r = { #app,        title,     repo, deps,   \
                                   posix_asset, win_asset, how };        \
        return release_install(&r);                                      \
    }
#include "../build/modules.gen.h"

#undef OSR_RELEASE
#define OSR_RELEASE(app, title, repo, deps, posix_asset, win_asset, how) \
    { "provide_" #app, provide_##app, 1, 0 },
const Builder bld_apps[] = {
#include "../build/modules.gen.h"
    { NULL, NULL, 0, 0 }
};
