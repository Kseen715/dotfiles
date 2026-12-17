/* modules/thunderbird.c -- Thunderbird plus the rice's Mozilla profile layer.
 * The official tarball builder owns version checks for its system install.
 * A theme switch only reapplies the palette to existing profiles. C89 + POSIX.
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

static int build_thunderbird(void *ctx) {
    (void)ctx;
    return osr_build_run("provide_thunderbird_tarball");
}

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

/* Gecko keys its startup cache by build ID, so a same-build omni.ja
 * replacement needs a one-time cache invalidation for each existing profile. */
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

/* The Exchange quota bar add-on (dotfiles thunderbird/ews-quota), packed once
 * and dropped into every profile's extensions/ folder, where Thunderbird picks
 * it up on the next launch. Not osr_install_layer: its one-time .bak copy would
 * sit beside the XPI and look to Thunderbird like a second, broken add-on. */
static void thunderbird_install_addon(const char *root) {
    static const char *const files[] = { "manifest.json", "schema.json",
                                         "implementation.js" };
    Str src, xpi, profiles, dst, paths[3];
    char pid[32];
    char *argv[9];
    size_t i, pos = 0;
    Line line;
    int ok = 1;

    str_initv(&src, &xpi, &profiles, &dst, (Str *)NULL);
    str_setz(&src, osr_mod_dotfiles(), "/thunderbird/ews-quota",
             (const char *)NULL);
    if (!dir_exists(src.p)) goto done;
    if (!osr_have_cmd("python3")) {
        osr_warn(
            "python3 is missing - skipping the Thunderbird Exchange quota add-on");
        goto done;
    }
    sprintf(pid, "%ld", (long)getpid());
    str_setz(&xpi, osr_tmpdir(), "/osr-ews-quota-", pid, ".xpi",
             (const char *)NULL);
    /* `zipfile -c` names each entry by its basename, as an XPI needs. */
    argv[0] = (char *)"python3";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"zipfile";
    argv[3] = (char *)"-c";
    argv[4] = xpi.p;
    for (i = 0; i < 3; i++) {
        str_init(&paths[i]);
        str_setz(&paths[i], src.p, "/", files[i], (const char *)NULL);
        argv[5 + i] = paths[i].p;
    }
    argv[8] = NULL;
    ok = osr_run(argv) == 0;
    for (i = 0; i < 3; i++) str_free(&paths[i]);
    if (ok) osr_mozilla_profiles(&profiles, root);
    while (ok && next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        str_reset(&dst);
        str_add(&dst, line.start, line.len);
        str_addz(&dst, "/extensions");
        osr_mkdir_p(dst.p);
        str_addz(&dst, "/ews-quota@os-rice.xpi");
        if (file_exists(dst.p) && osr_files_equal(xpi.p, dst.p)) continue;
        argv[0] = (char *)"cp";
        argv[1] = (char *)"-f";
        argv[2] = xpi.p;
        argv[3] = dst.p;
        argv[4] = NULL;
        ok = osr_run_user(argv) == 0;
    }
    if (xpi.len > 0) (void)unlink(xpi.p);
    if (!ok)
        osr_warn("could not install the Thunderbird Exchange quota add-on");
done:
    str_freev(&src, &xpi, &profiles, &dst, (Str *)NULL);
}

/* TbSync's Exchange add-on is the user's own install, so the patcher rewrites
 * whatever version is there. The new file is staged in the profile, not in
 * extensions/ where it would look like a second add-on, and renamed over the
 * old one: a running Thunderbird keeps reading the old file until restart. */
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

int osrm_thunderbird(void) {
    static const char *const pkgs[] = { "thunderbird", NULL };
    static const char *const apt_runtime[] = { "thunderbird-runtime",
                                               "libx11-xcb1", "python3", NULL };
    static const char *const patch_runtime[] = { "python3", NULL };
    Str spec, js, css, legacy, config, xdg;
    const char *root;
    const char *xdg_home;
    int is_temp = 0;
    int vendor;
    int ok = 1;

    str_init(&spec);
    osr_pkgmap_resolve(&spec, "thunderbird");
    vendor = strcmp(str_text(&spec), "source:provide_thunderbird_tarball") == 0;
    str_free(&spec);
    if (!osr_theme_only()) {
        if (vendor) {
            if (strcmp(env_str("OSR_ARCH", ""), "x86_64") == 0)
                ok = osr_pkg_install_step("Installing the Thunderbird runtime",
                                          strcmp(osr_mod_pkg(), "apt") == 0
                                              ? apt_runtime
                                              : patch_runtime);
            if (ok)
                ok =
                    osr_step("Installing Thunderbird", build_thunderbird, NULL);
        } else {
            ok = osr_pkg_install_step("Installing Thunderbird", pkgs);
            if (ok) thunderbird_warn_old();
        }
    }

    str_initv(&js, &css, &legacy, &config, &xdg, (Str *)NULL);
    str_setz(&legacy, osr_mod_home(), "/.thunderbird", (const char *)NULL);
    xdg_home = env_str("XDG_CONFIG_HOME", "");
    if (*xdg_home == '/' && strcmp(env_str("HOME", ""), osr_mod_home()) == 0)
        str_addz(&config, xdg_home);
    else
        str_setz(&config, osr_mod_home(), "/.config", (const char *)NULL);
    str_setz(&xdg, config.p, "/thunderbird", (const char *)NULL);
    /* Recent releases use XDG for new profiles and keep existing legacy roots.
     */
    root = dir_exists(legacy.p) ? legacy.p : xdg.p;
    if (vendor && !osr_theme_only() && ok)
        thunderbird_invalidate_old_caches(root);
    {
        Str base;
        str_init(&base);
        str_addzz(&base, osr_mod_dotfiles(), "/thunderbird/user.js",
                  (const char *)NULL);
        if (file_exists(str_text(&base))) str_addz(&js, str_text(&base));
        str_free(&base);
    }
    (void)osr_theme_source(&css, "thunderbird", "userChrome.css", &is_temp);
    if (js.len > 0 || css.len > 0) {
        if (vendor && !osr_theme_only() && ok) {
            ok = thunderbird_create_profile(root, config.p);
            root = dir_exists(legacy.p) ? legacy.p : xdg.p;
        }
        ok = osr_install_mozilla_layer(root, str_text(&js), str_text(&css))
             && ok;
    }
    /* Optional like the LDAP patch: a failure warns, Thunderbird still
     * installs. */
    if (!osr_theme_only()) {
        thunderbird_install_addon(root);
        thunderbird_patch_tbsync(root);
    }
    if (is_temp && css.len > 0) (void)unlink(str_text(&css));

    str_freev(&js, &css, &legacy, &config, &xdg, (Str *)NULL);
    return ok;
}
