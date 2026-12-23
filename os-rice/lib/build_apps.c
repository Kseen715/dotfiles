/* lib/build_apps.c -- desktop apps whose GitHub releases carry native
 * installers for both systems: the ArtCraft apps (github.com/storytold/<app>)
 * and DBDelve.
 *
 * Neither vendor runs a package repository, so the release is the route and a
 * rerun is the update: each builder compares the installed version with the
 * newest release.
 *
 *   ArtCraft   .deb, .rpm or Arch package through the system's manager, else
 *              the tarball into /usr/local; an MSI on Windows
 *   DBDelve    the tarball's own installer into ~/.local; a setup .exe on
 *              Windows. pacman.map takes the AUR package instead.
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

#define DBDELVE_REPO "ShayanAbbas1/dbdelve"

/* The ArtCraft apps: name, and the title its installer registers. The
 * builders and the table at the bottom both expand from here. */
#define CRAFT_APPS(X)             \
    X(cadcraft, "CadCraft")       \
    X(deckcraft, "DeckCraft")     \
    X(designcraft, "DesignCraft") \
    X(effectcraft, "EffectCraft") \
    X(figcraft, "FigCraft")       \
    X(filmcraft, "FilmCraft")     \
    X(gridcraft, "GridCraft")     \
    X(lightcraft, "LightCraft")   \
    X(pdfcraft, "PdfCraft")       \
    X(photocraft, "PhotoCraft")   \
    X(soundcraft, "SoundCraft")   \
    X(vectorcraft, "VectorCraft") \
    X(wordcraft, "WordCraft")

#ifndef _WIN32

/* release_arch -- this machine's arch as both vendors name it. Dies where they
 * publish no build: another arch, or a musl system. */
static const char *release_arch(const char *title) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    const char *arch = bld_arch_map(names, title);

    if (!bld_has_glibc())
        osr_die("%s publishes glibc builds only, which do not run here", title);
    return arch;
}

/* craft_tarball -- the release tarball at url, whose top directory is stem,
 * into /usr/local: it holds bin/ and share/, so it is laid over the prefix. */
static void craft_tarball(const char *url, const char *stem,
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

/* craft_install -- one ArtCraft app, installed or upgraded to its newest
 * release. Every package carries `<app>-cli`, which reports the version
 * however the app was installed. */
static int craft_install(const char *app, const char *title) {
    static const char *const deps[] = { "craft-deps", NULL };
    const char *arch = release_arch(title);
    const char *mgr = osr_mod_pkg();
    const char *ext = strcmp(mgr, "apt") == 0      ? ".deb"
                      : strcmp(mgr, "dnf") == 0    ? ".rpm"
                      : strcmp(mgr, "pacman") == 0 ? ".pkg.tar.zst"
                                                   : ".tar.gz";
    Str repo, cli, tag, stem, file, url;

    str_initv(&repo, &cli, &tag, &stem, &file, &url, (Str *)NULL);
    str_setz(&repo, "storytold/", app, (const char *)NULL);
    str_setz(&cli, app, "-cli", (const char *)NULL);
    if (bld_release_check(&tag, repo.p, title, cli.p)) {
        str_setz(&stem, app, "-", bld_tag_bare(&tag), "-linux-", arch,
                 (const char *)NULL);
        str_setz(&file, stem.p, ext, (const char *)NULL);
        bld_gh_asset(&url, repo.p, &tag, file.p);
        bld_pkg(deps);
        if (strcmp(ext, ".tar.gz") == 0)
            craft_tarball(url.p, stem.p, title);
        else
            (void)bld_install_local_pkg(url.p, file.p, title);
    }
    str_freev(&repo, &cli, &tag, &stem, &file, &url, (Str *)NULL);
    return 1;
}

/* dbdelve_run_installer -- the release tarball at url, whose top directory is
 * stem, through its own install.sh, run as the user: it writes ~/.local
 * only. */
static void dbdelve_run_installer(const char *url, const char *stem) {
    static const char *const deps[] = { "dbdelve-deps", NULL };
    Str tmp, script;
    char *argv[3];
    int rc;

    bld_pkg(deps);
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
    if (rc != 0) osr_die("DBDelve's installer failed");
}

/* provide_dbdelve -- install or upgrade DBDelve. The installed version is a
 * stamp this builder writes, since the binary reports none; after DBDelve
 * updates itself the stamp is stale and a rerun reinstalls once. */
static int provide_dbdelve(void) {
    const char *arch = release_arch("DBDelve");
    Str binary, stamp, have, tag, stem, file, url;

    str_initv(&binary, &stamp, &have, &tag, &stem, &file, &url, (Str *)NULL);
    str_setz(&binary, osr_mod_home(), "/.local/bin/dbdelve",
             (const char *)NULL);
    str_setz(&stamp, osr_mod_home(), "/.local/share/dbdelve/.osr-version",
             (const char *)NULL);
    if (access(binary.p, X_OK) == 0) bld_read_stamp(&have, stamp.p);

    if (!osr_github_latest_quiet(&tag, DBDELVE_REPO)) {
        if (have.len == 0) osr_die("failed to resolve the latest DBDelve");
        osr_warnf("could not look up the latest DBDelve - keeping %s", have.p);
    } else if (bld_version_plan("DBDelve", str_text(&have),
                                bld_tag_bare(&tag))) {
        str_setz(&stem, "dbdelve-", bld_tag_bare(&tag), "-linux-", arch,
                 (const char *)NULL);
        str_setz(&file, stem.p, ".tar.gz", (const char *)NULL);
        bld_gh_asset(&url, DBDELVE_REPO, &tag, file.p);
        dbdelve_run_installer(url.p, stem.p);
        str_setz(&have, bld_tag_bare(&tag), "\n", (const char *)NULL);
        (void)osr_write_user(stamp.p, have.p);
    }
    str_freev(&binary, &stamp, &have, &tag, &stem, &file, &url, (Str *)NULL);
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
 * of installed programs, into have; 0 when it is not there. Neither vendor's
 * installer touches PATH, so this list is the one place that knows. */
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

/* release_install -- install or upgrade title from the newest release of repo,
 * whose asset is <app>-<version><suffix>. For this account, which needs no
 * Administrator, unless the program is already installed for every account:
 * that copy is upgraded where it is. */
static int release_install(const char *app, const char *title, const char *repo,
                           const char *suffix, const Installer *how) {
    Str have, tag, asset, url;
    char file[OSR_PATH_MAX];
    int machine, ok = 1;

    str_initv(&have, &tag, &asset, &url, (Str *)NULL);
    machine = installed_version(&have, HKEY_LOCAL_MACHINE, title);
    if (!machine) (void)installed_version(&have, HKEY_CURRENT_USER, title);

    if (!osr_github_latest_quiet(&tag, repo)) {
        ok = have.len > 0;
        osr_warnf("could not look up the latest %s%s%s", title,
                  ok ? " - keeping " : "", str_text(&have));
    } else if (bld_version_plan(title, str_text(&have), bld_tag_bare(&tag))) {
        str_setz(&asset, app, "-", bld_tag_bare(&tag), suffix,
                 (const char *)NULL);
        bld_gh_asset(&url, repo, &tag, asset.p);
        ok = osr_fetch_artifact(url.p, file, sizeof(file));
        if (ok) {
            ok = machine ? osr_run_installer(how->kind, file, how->machine_args,
                                             title)
                         : osr_run_user_installer(how->kind, file,
                                                  how->user_args, title);
            (void)DeleteFileA(file);
        }
    }
    str_freev(&have, &tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* craft_install -- one ArtCraft app from its MSI. */
static int craft_install(const char *app, const char *title) {
    static const Installer msi = { OSR_ARTIFACT_MSI, "", "ALLUSERS=1" };
    const char *arch = env_str("OSR_ARCH", "");
    Str repo;
    int ok;

    if (strcmp(arch, "x86_64") != 0 && strcmp(arch, "arm64") != 0) {
        osr_warnf("%s publishes no Windows build for %s", title, arch);
        return 0;
    }
    str_init(&repo);
    str_setz(&repo, "storytold/", app, (const char *)NULL);
    ok = release_install(app, title, repo.p,
                         strcmp(arch, "arm64") == 0 ? "-windows-arm64.msi"
                                                    : "-windows-x64.msi",
                         &msi);
    str_free(&repo);
    return ok;
}

/* provide_dbdelve -- DBDelve from its Inno Setup installer (x86_64 only, which
 * the windows.map row says). */
static int provide_dbdelve(void) {
    static const Installer setup = {
        OSR_ARTIFACT_SETUP,
        "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER",
        "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS"
    };

    return release_install("dbdelve", "DBDelve", DBDELVE_REPO,
                           "-windows-x86_64-setup.exe", &setup);
}

#endif /* _WIN32 */

/* --- the registry ---------------------------------------------------- */

#define CRAFT_BUILDER(app, title) \
    static int provide_##app(void) { return craft_install(#app, title); }
CRAFT_APPS(CRAFT_BUILDER)
#undef CRAFT_BUILDER

#define CRAFT_ROW(app, title) { "provide_" #app, provide_##app, 1, 0 },
const Builder bld_apps[] = { CRAFT_APPS(CRAFT_ROW){ "provide_dbdelve",
                                                    provide_dbdelve, 1, 0 },
                             { NULL, NULL, 0, 0 } };
#undef CRAFT_ROW
