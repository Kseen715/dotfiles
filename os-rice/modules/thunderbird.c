/* modules/thunderbird.c -- Thunderbird plus the rice's Mozilla profile layer
 * (user.js, the theme's userChrome.css), the dotfiles' own add-ons and the
 * TbSync login retry patch. Where pkgmap routes thunderbird to the official
 * tarball, its builder owns the version checks for that system install. A
 * theme switch only reapplies the palette to existing profiles. C89 + POSIX.
 */
#include "../lib/build.h"
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

OSR_MODULE("thunderbird", thunderbird, OSR_POSIX, THEMABLE)

/* build_thunderbird -- the osr_step body: run the tarball builder. */
static int build_thunderbird(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_thunderbird_tarball");
}

/* thunderbird_create_profile -- when root holds no profile, create
 * default-release with the tarball's own binary, headless, seeing config as
 * its XDG config home, so the profile layer has somewhere to land. Returns 1
 * on success or when a profile exists. */
static int thunderbird_create_profile(const char *root, const char *config) {
    Str profiles, binary, home, xdg;
    char *argv[8];
    int ok = 1;

    str_initv(&profiles, &binary, &home, &xdg, (Str *)NULL);
    osr_mozilla_profiles(&profiles, root);
    if (profiles.len == 0) {
        str_setz(&binary, osr_thunderbird_prefix(), "/thunderbird",
                 (const char *)NULL);
        str_setz(&home, "HOME=", osr_mod_home(), (const char *)NULL);
        str_setz(&xdg, "XDG_CONFIG_HOME=", config, (const char *)NULL);
        argv[0] = (char *)"env";
        argv[1] = home.p;
        argv[2] = xdg.p;
        argv[3] = (char *)"MOZ_HEADLESS=1";
        argv[4] = binary.p;
        argv[5] = (char *)"-CreateProfile";
        argv[6] = (char *)"default-release";
        argv[7] = NULL;
        ok = osr_run_step_user("Creating the Thunderbird profile", argv);
    }
    str_freev(&profiles, &binary, &home, &xdg, (Str *)NULL);
    return ok;
}

/* thunderbird_invalidate_old_caches -- add InvalidateCaches=1 to each
 * profile's compatibility.ini that is not newer than the installed omni.ja.
 * Gecko keys its startup cache by build ID, so a same-build omni.ja
 * replacement would otherwise keep serving the old cache. */
static void thunderbird_invalidate_old_caches(const char *root) {
    Str path, profiles;
    struct stat archive, compatibility;
    size_t pos = 0;
    Line line;

    str_initv(&path, &profiles, (Str *)NULL);
    str_setz(&path, osr_thunderbird_prefix(), "/omni.ja", (const char *)NULL);
    if (stat(path.p, &archive) == 0) osr_mozilla_profiles(&profiles, root);
    while (next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        str_reset(&path);
        str_add(&path, line.start, line.len);
        str_addz(&path, "/compatibility.ini");
        if (stat(path.p, &compatibility) == 0
            && compatibility.st_mtime <= archive.st_mtime
            && !osr_ensure_line(path.p, "\nInvalidateCaches=1"))
            osr_warnf(
                "could not invalidate the Thunderbird startup cache under %s",
                root);
    }
    str_freev(&path, &profiles, (Str *)NULL);
}

/* pack_addon -- zip the add-on's three files from src into the XPI at xpi
 * with python3's zipfile, whose `-c` names each entry by its basename, as an
 * XPI needs. Returns 1 when python3 exited 0. */
static int pack_addon(const char *src, const char *const files[3],
                      const char *xpi) {
    Str paths[3];
    char *argv[9];
    size_t i;
    int ok;

    argv[0] = (char *)"python3";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"zipfile";
    argv[3] = (char *)"-c";
    argv[4] = (char *)xpi;
    for (i = 0; i < 3; i++) {
        str_init(&paths[i]);
        str_setz(&paths[i], src, "/", files[i], (const char *)NULL);
        argv[5 + i] = paths[i].p;
    }
    argv[8] = NULL;
    ok = osr_run(argv) == 0;
    for (i = 0; i < 3; i++) str_free(&paths[i]);
    return ok;
}

/* thunderbird_install_addon -- pack the dotfiles' add-on thunderbird/<name>
 * once and copy it into every profile's extensions/ as <name>@os-rice.xpi,
 * where Thunderbird loads it on the next launch. A failure warns. Not
 * osr_install_layer: its .bak copy beside the XPI would look to Thunderbird
 * like a second, broken add-on. */
static void thunderbird_install_addon(const char *root, const char *name,
                                      const char *const files[3]) {
    Str src, xpi, profiles, dst;
    size_t pos = 0;
    Line line;
    int ok;

    str_initv(&src, &xpi, &profiles, &dst, (Str *)NULL);
    str_setz(&src, osr_mod_dotfiles(), "/thunderbird/", name,
             (const char *)NULL);
    if (!dir_exists(src.p)) goto done;
    if (!osr_have_cmd("python3")) {
        osr_warnf("python3 is missing - skipping the Thunderbird %s add-on",
                  name);
        goto done;
    }
    ok = osr_tmp_file(&xpi, name, ".xpi") && pack_addon(src.p, files, xpi.p);
    if (ok) osr_mozilla_profiles(&profiles, root);
    while (ok && next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        str_reset(&dst);
        str_add(&dst, line.start, line.len);
        str_addz(&dst, "/extensions");
        osr_mkdir_p(dst.p);
        str_addzz(&dst, "/", name, "@os-rice.xpi", (const char *)NULL);
        if (file_exists(dst.p) && osr_files_equal(xpi.p, dst.p)) continue;
        ok = osr_cp(xpi.p, dst.p, 0);
    }
    (void)unlink(xpi.p);
    if (!ok) osr_warnf("could not install the Thunderbird %s add-on", name);
done:
    str_freev(&src, &xpi, &profiles, &dst, (Str *)NULL);
}

/* thunderbird_patch_tbsync -- apply the Exchange login retry patch
 * (modules/src/thunderbird-eas-retry.py) to the TbSync EAS add-on in every
 * profile that has it, whatever version the user installed. A failure warns.
 * The patched XPI is staged in the profile, not in extensions/ where it would
 * look like a second add-on, and renamed over the old one: a running
 * Thunderbird keeps reading the old file until restart. */
static void thunderbird_patch_tbsync(const char *root) {
    Str script, profiles, xpi, staged, ini;
    char *argv[5];
    size_t pos = 0;
    Line line;
    int ok;

    str_initv(&script, &profiles, &xpi, &staged, &ini, (Str *)NULL);
    str_setz(&script, osr_mod_root(), "/modules/src/thunderbird-eas-retry.py",
             (const char *)NULL);
    osr_mozilla_profiles(&profiles, root);
    while (next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        str_reset(&xpi);
        str_add(&xpi, line.start, line.len);
        str_setz(&staged, xpi.p, "/.osr-eas4tbsync.xpi", (const char *)NULL);
        str_setz(&ini, xpi.p, "/compatibility.ini", (const char *)NULL);
        str_addz(&xpi, "/extensions/eas4tbsync@jobisoft.de.xpi");
        if (!file_exists(xpi.p)) continue;

        (void)unlink(staged.p);
        argv[0] = (char *)"python3";
        argv[1] = script.p;
        argv[2] = xpi.p;
        argv[3] = staged.p;
        argv[4] = NULL;
        ok = osr_have_cmd("python3") && osr_run_user(argv) == 0;
        if (ok && file_exists(staged.p)) {
            ok = rename(staged.p, xpi.p) == 0;
            if (ok && file_exists(ini.p))
                ok = osr_ensure_line(ini.p, "\nInvalidateCaches=1");
            if (ok) osr_info("applied the TbSync Exchange login retry patch");
        }
        if (!ok) {
            (void)unlink(staged.p);
            osr_warn("could not apply the TbSync Exchange login retry patch");
        }
    }
    str_freev(&script, &profiles, &xpi, &staged, &ini, (Str *)NULL);
}

/* thunderbird_warn_old -- warn when the installed Thunderbird is older than
 * 140, whose packages have no Exchange/EWS accounts. */
static void thunderbird_warn_old(void) {
    Str raw;
    char *argv[] = { (char *)"thunderbird", (char *)"--version", NULL };
    const char *p;
    long major;

    str_init(&raw);
    if (osr_have_cmd("thunderbird") && osr_run_capture(argv, &raw)) {
        p = str_text(&raw);
        while (*p != '\0' && (*p < '0' || *p > '9')) p++;
        major = atol(p);
        if (major > 0 && major < 140)
            osr_warnf(
                "Thunderbird %ld is older than 140 - Exchange/EWS accounts "
                "are unavailable in this package",
                major);
    }
    str_free(&raw);
}

/* install_thunderbird -- the official tarball when vendor (after its runtime
 * libraries, on x86_64), else the distro package. Returns 1 on success. */
static int install_thunderbird(int vendor) {
    static const char *const pkgs[] = { "thunderbird", NULL };
    static const char *const apt_runtime[] = { "thunderbird-runtime",
                                               "libx11-xcb1", "python3", NULL };
    static const char *const patch_runtime[] = { "python3", NULL };
    int ok = 1;

    if (!vendor) {
        ok = osr_pkg_install_step("Installing Thunderbird", pkgs);
        if (ok) thunderbird_warn_old();
        return ok;
    }
    if (strcmp(env_str("OSR_ARCH", ""), "x86_64") == 0)
        ok = osr_pkg_install_step(
            "Installing the Thunderbird runtime",
            strcmp(osr_mod_pkg(), "apt") == 0 ? apt_runtime : patch_runtime);
    if (ok) ok = osr_step("Installing Thunderbird", build_thunderbird, NULL);
    return ok;
}

/* config_home -- append the riced account's XDG config home to out:
 * $XDG_CONFIG_HOME when it is absolute and this process runs with that
 * account's $HOME, else ~/.config. */
static void config_home(Str *out) {
    const char *xdg_home = env_str("XDG_CONFIG_HOME", "");

    if (*xdg_home == '/' && strcmp(env_str("HOME", ""), osr_mod_home()) == 0)
        str_addz(out, xdg_home);
    else
        str_addzz(out, osr_mod_home(), "/.config", (const char *)NULL);
}

int osrm_thunderbird(void) {
    /* Over 40 lines: every step keys on the same two facts, the vendor route
     * and the profile root, which a created profile can move. */
    static const char *const api_files[] = { "manifest.json", "schema.json",
                                             "implementation.js" };
    static const char *const reply_files[] = { "manifest.json", "background.js",
                                               "chain.js" };
    Str spec, js, css, legacy, config, xdg;
    const char *root;
    int is_temp = 0;
    int vendor;
    int ok = 1;

    str_initv(&spec, &js, &css, &legacy, &config, &xdg, (Str *)NULL);
    osr_pkgmap_resolve(&spec, "thunderbird");
    vendor = strcmp(str_text(&spec), "source:provide_thunderbird_tarball") == 0;
    if (!osr_theme_only()) ok = install_thunderbird(vendor);

    /* Recent releases use XDG for new profiles and keep existing legacy
     * roots. */
    str_setz(&legacy, osr_mod_home(), "/.thunderbird", (const char *)NULL);
    config_home(&config);
    str_setz(&xdg, config.p, "/thunderbird", (const char *)NULL);
    root = dir_exists(legacy.p) ? legacy.p : xdg.p;
    if (vendor && !osr_theme_only() && ok)
        thunderbird_invalidate_old_caches(root);

    str_addzz(&js, osr_mod_dotfiles(), "/thunderbird/user.js",
              (const char *)NULL);
    if (!file_exists(str_text(&js))) str_reset(&js);
    (void)osr_theme_source(&css, "thunderbird", "userChrome.css", &is_temp);
    if (js.len > 0 || css.len > 0) {
        if (vendor && !osr_theme_only() && ok) {
            ok = thunderbird_create_profile(root, config.p);
            root = dir_exists(legacy.p) ? legacy.p : xdg.p;
        }
        ok = osr_install_mozilla_layer(root, str_text(&js), str_text(&css))
             && ok;
    }

    /* Optional, like the tarball builder's LDAP photo patch: a failure warns
     * and Thunderbird is still installed. */
    if (!osr_theme_only()) {
        thunderbird_install_addon(root, "ews-quota", api_files);
        thunderbird_install_addon(root, "full-conversation", api_files);
        thunderbird_install_addon(root, "reply-chain", reply_files);
        thunderbird_patch_tbsync(root);
    }
    if (is_temp && css.len > 0) (void)unlink(str_text(&css));

    str_freev(&spec, &js, &css, &legacy, &config, &xdg, (Str *)NULL);
    return ok;
}
