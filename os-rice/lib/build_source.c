/* lib/build_source.c -- builders whose main route is a large source build:
 * AmneziaVPN (Qt/QML, where there is no release for this arch) and GPaste
 * (meson, versioned against the running GNOME Shell).
 *
 * A builder is static and reached through bld_source, the table at the
 * bottom, which lib/build.c searches.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "buildkit.h"
#include "fetch.h"
#include "module.h"
#include "needs.h"

#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

/* --- AmneziaVPN ----------------------------------------------------------
 * The release binary where there is one for this arch, else a full Qt/QML
 * source build, inside one builder so the pkgmap row stays one method. */

static int provide_amneziavpn_source(void);

/* provide_amneziavpn -- AmneziaVPN from the release's QtIFW installer into
 * /opt/AmneziaVPN, or the source build where there is no release for this
 * arch or it cannot be fetched. */
static int provide_amneziavpn(void) {
    /* Over 40 lines: the release route with its fallback at each step. */
    Str tag, tmp, tar_path, url, bin;
    char *argv[10];
    int rc;

    /* The caller probes `amneziavpn` (§2); a prebuilt install may have left
     * only `AmneziaVPN`. */
    if (osr_have_cmd("AmneziaVPN")) {
        osr_info_installed("AmneziaVPN", NULL);
        return 1;
    }

    if (strcmp(bld_arch(), "x86_64") != 0) {
        osr_warnf(
            "no AmneziaVPN release binary for arch %s - falling back to the source build",
            bld_arch());
        return provide_amneziavpn_source();
    }
    /* Quiet: an unreachable API means the fallback, not the end. */
    str_init(&tag);
    if (osr_github_latest_quiet(
            &tag, "amnezia-vpn/amnezia-client")) { /* 4.8.21.0, no v */
        osr_infof("installing AmneziaVPN %s", str_text(&tag));
        str_initv(&tmp, &tar_path, &url, &bin, (Str *)NULL);
        if (!bld_make_tmp_dir(&tmp))
            osr_die("failed to create a temporary directory");
        str_addzz(&tar_path, str_text(&tmp), "/amnezia.tar",
                  (const char *)NULL);
        str_setz(&bin, "AmneziaVPN_", str_text(&tag), "_linux_x64.tar",
                 (const char *)NULL);
        bld_gh_asset(&url, "amnezia-vpn/amnezia-client", &tag, str_text(&bin));
        str_reset(&bin);
        if (osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            if (bld_unpack(tar_path.p, tmp.p))
                (void)bld_find_path(&bin, str_text(&tmp), ".bin");
        }
        if (bin.len > 0) {
            (void)chmod(str_text(&bin), 0755);
            argv[0] = bin.p;
            argv[1] = (char *)"install";
            argv[2] = (char *)"--root";
            argv[3] = (char *)"/opt/AmneziaVPN";
            argv[4] = (char *)"--accept-licenses";
            argv[5] = (char *)"--accept-messages";
            argv[6] = (char *)"--confirm-command";
            argv[7] = (char *)"-p";
            argv[8] = (char *)"minimal";
            argv[9] = NULL;
            rc = osr_run_root(argv);
            bld_rm_rf(str_text(&tmp));
            /* An installer that ran and failed is a broken target that a
             * 40-minute build will not fix. */
            if (rc != 0)
                osr_die("AmneziaVPN headless install failed (exit %d)", rc);
            bld_link_bin("/opt/AmneziaVPN/AmneziaVPN", "amneziavpn");
            str_freev(&tag, &tmp, &tar_path, &url, &bin, (Str *)NULL);
            return 1;
        }
        bld_rm_rf(str_text(&tmp));
        str_freev(&tmp, &tar_path, &url, &bin, (Str *)NULL);
    }
    osr_warnf(
        "AmneziaVPN release binary unavailable (tag='%s') - falling back to the "
        "source build. Have God with you: a full Qt/QML compile and link, plus its "
        "conan deps, can be >24GB RSS observed. Lower OSR_BUILD_JOBS or add swap "
        "if it OOMs.",
        tag.len > 0 ? str_text(&tag) : "unresolved");
    str_free(&tag);
    return provide_amneziavpn_source();
}

/* amnezia_checkout -- the client's source in src: a fresh clone, or the
 * checkout a failed build kept, which a retry resumes. Dies on failure. */
static void amnezia_checkout(char *src) {
    Str cml;
    char *argv[8];

    str_init(&cml);
    str_addzz(&cml, src, "/CMakeLists.txt", (const char *)NULL);
    if (file_exists(str_text(&cml))) {
        osr_infof(
            "reusing the existing amnezia-client checkout (%s) - rebuild is incremental",
            src);
        /* Only the reuse path needs this; --recursive already did it on a
         * fresh clone. */
        argv[0] = (char *)"git";
        argv[1] = (char *)"submodule";
        argv[2] = (char *)"update";
        argv[3] = (char *)"--init";
        argv[4] = (char *)"--recursive";
        argv[5] = NULL;
        if (bld_run_in_dir(src, AS_USER, argv) != 0)
            osr_die("amnezia-client submodule checkout failed");
    } else {
        (void)osr_rm_rf_user(src);
        argv[0] = (char *)"git";
        argv[1] = (char *)"clone";
        argv[2] = (char *)"--depth";
        argv[3] = (char *)"1";
        argv[4] = (char *)"--recursive";
        argv[5] = (char *)"https://github.com/amnezia-vpn/amnezia-client.git";
        argv[6] = src;
        argv[7] = NULL;
        if (osr_run_user(argv) != 0) osr_die("failed to clone amnezia-client");
    }
    str_free(&cml);
}

/* amnezia_build -- configure, compile and install the checkout in src into
 * /opt/AmneziaVPN. Dies on failure, keeping the checkout. */
static void amnezia_build(char *src) {
    /* Over 40 lines: three cmake commands, each with its own failure. */
    Str bld, jobs;
    char *argv[9];

    str_init(&bld);
    str_addzz(&bld, src, "/build", (const char *)NULL);
    /* Configure and build as OSR_USER: cmake's conan provider writes ~/.conan2
     * and pulls the prebuilt recipes, which must NOT land in root's home (§8).
     * CMAKE_PREFIX_PATH=/usr points it at the distro Qt6. */
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"-S";
    argv[2] = src;
    argv[3] = (char *)"-B";
    argv[4] = bld.p;
    argv[5] = (char *)"-DCMAKE_BUILD_TYPE=Release";
    argv[6] = (char *)"-DCMAKE_PREFIX_PATH=/usr";
    argv[7] = (char *)"-DCMAKE_INSTALL_PREFIX=/opt/AmneziaVPN";
    argv[8] = NULL;
    if (osr_run_user(argv) != 0)
        osr_die("amnezia-client cmake configure failed");

    str_init(&jobs);
    str_addzz(&jobs,
              "CMAKE_BUILD_PARALLEL_LEVEL=", env_str("OSR_BUILD_JOBS", "1"),
              (const char *)NULL);
    argv[0] = (char *)"env";
    argv[1] = jobs.p;
    argv[2] = (char *)"cmake";
    argv[3] = (char *)"--build";
    argv[4] = bld.p;
    argv[5] = NULL;
    if (osr_run_user(argv) != 0)
        osr_die(
            "amnezia-client build failed (checkout kept at %s - rerun to resume; "
            "OOM? lower OSR_BUILD_JOBS or add swap)",
            src);
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"--install";
    argv[2] = bld.p;
    argv[3] = (char *)"--component";
    argv[4] = (char *)"AmneziaVPN";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) osr_die("amnezia-client install failed");
    str_freev(&bld, &jobs, (Str *)NULL);
}

/* amnezia_place_files -- place the desktop entry, icon and both command
 * names that the install component leaves at the prefix root, as upstream's
 * deploy/data/linux/post_install.sh does. Only warns. */
static void amnezia_place_files(void) {
    char *argv[6];

    argv[0] = (char *)"install";
    argv[1] = (char *)"-Dm";
    argv[2] = (char *)"0644";
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.desktop";
    argv[4] = (char *)"/usr/share/applications/AmneziaVPN.desktop";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0)
        osr_warn("failed to install the AmneziaVPN desktop entry");
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.png";
    argv[4] = (char *)"/usr/share/pixmaps/AmneziaVPN.png";
    if (osr_run_root(argv) != 0)
        osr_warn("failed to install the AmneziaVPN icon");

    /* The .desktop and the rice autostart run `AmneziaVPN`; lib/pkg.c probes
     * `amneziavpn`. */
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sf";
    argv[2] = (char *)"/opt/AmneziaVPN/bin/AmneziaVPN";
    argv[3] = (char *)"/usr/local/bin/AmneziaVPN";
    argv[4] = NULL;
    (void)osr_run_root(argv);
    argv[3] = (char *)"/usr/local/bin/amneziavpn";
    (void)osr_run_root(argv);
}

/* amnezia_service -- install and enable the privileged helper the client
 * talks to. Upstream ships a systemd unit only, so other inits get a
 * warning. */
static void amnezia_service(void) {
    char *argv[6];

    if (strcmp(osr_mod_init(), "systemd") != 0) {
        osr_warnf(
            "AmneziaVPN ships a systemd unit only - the background service is not "
            "enabled on %s",
            osr_mod_init());
        return;
    }
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0644";
    argv[3] = (char *)"/opt/AmneziaVPN/AmneziaVPN.service";
    argv[4] = (char *)"/etc/systemd/system/AmneziaVPN.service";
    argv[5] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"systemctl";
    argv[1] = (char *)"daemon-reload";
    argv[2] = NULL;
    (void)osr_run_root(argv);
    (void)osr_service_enable("AmneziaVPN");
}

/* provide_amneziavpn_source -- build the client from source, the fallback
 * of provide_amneziavpn. cmake is driven directly: upstream's
 * deploy/build.sh finds only an installer-layout Qt, never a distro Qt6, and
 * installs nothing. Heavy, a real-desktop concern (§9): linking peaks above
 * 24 GB RSS, so OSR_BUILD_JOBS caps parallelism (default 1). */
static int provide_amneziavpn_source(void) {
    /* Qt 6.10+ with the components client/ and service/ ask for. No
     * qt6-webengine: nothing links it now and it is the single largest dep. */
    static const char *const deps[] = { "build",
                                        "cmake",
                                        "git",
                                        "conan",
                                        "openssl",
                                        "qt6-base",
                                        "qt6-declarative",
                                        "qt6-svg",
                                        "qt6-tools",
                                        "qt6-5compat",
                                        "qt6-remoteobjects",
                                        "qt6-wayland",
                                        NULL };
    Str src;

    if (strcmp(bld_arch(), "x86_64") != 0)
        osr_warnf(
            "AmneziaVPN upstream builds/tests x86_64 only - building on %s anyway",
            bld_arch());
    bld_pkg(deps);

    str_init(&src);
    str_addzz(&src, osr_mod_home(), BLD_SRC_DIR "amneziavpn",
              (const char *)NULL);
    amnezia_checkout(src.p);
    if (!osr_need_met("ram", ">", "24GiB"))
        osr_warnf("linking AmneziaVPN takes over 24GiB of memory, and this "
                  "system has %s - it may run out",
                  env_str("OSR_RAM_TOTAL", "less"));
    amnezia_build(src.p);
    amnezia_place_files();
    amnezia_service();
    (void)osr_rm_rf_user(src.p);

    str_free(&src);
    return 1;
}

/* --- GPaste --------------------------------------------------------------
 * GPaste is versioned against GNOME Shell (v50.x speaks the Shell 50
 * extension API, v45.x 45's), so the right tag is the newest one whose major
 * matches the running gnome-shell. Source is the only route on Debian/Ubuntu:
 * resolute ships 45.3 with metadata.json merely widened to "50", and the
 * Shell refuses its GrabAccelerators call, so the daemon falls back to
 * polling X selections (a flickering selection) and a Wayland session gets
 * no clipboard history at all.
 *
 * The prefix is /usr: GIRepository searches the libdir gobject-introspection
 * was built with plus $GI_TYPELIB_PATH, never XDG_DATA_DIRS, so under
 * /usr/local the extension dies on `Typelib file ... not found`. */
#define GPASTE_REPO "Keruspe/GPaste"

/* first_major -- the major version out of a "<words> <version>" line: the
 * last word up to its first dot; 0 when there is none. */
static int first_major(Str *out, const char *text) {
    const char *last = text;
    const char *p;

    for (p = text; *p != '\0'; p++) {
        if (*p == ' ') last = p + 1;
    }
    if (*last == '\0') return 0;
    str_reset(out);
    while (*last != '\0' && *last != '.' && !is_space(*last))
        str_addc(out, *last++);
    return out->len > 0;
}

/* tool_major -- first_major of the first line `<tool> <arg>` prints; 0 when
 * the tool is missing or prints none. */
static int tool_major(Str *out, const char *tool, const char *arg) {
    Str raw;
    char *argv[3];
    size_t pos = 0;
    Line l;
    int ok = 0;

    if (!osr_have_cmd(tool)) return 0;
    str_init(&raw);
    argv[0] = (char *)tool;
    argv[1] = (char *)arg;
    argv[2] = NULL;
    if (osr_run_capture(argv, &raw)
        && next_line(str_text(&raw), raw.len, &pos, &l)) {
        Str line;
        str_init(&line);
        str_add(&line, l.start, l.len);
        ok = first_major(out, str_text(&line));
        str_free(&line);
    }
    str_free(&raw);
    return ok;
}

/* gpaste_typelib_ok -- does GPaste-2.typelib sit in a system libdir
 * GIRepository searches: the multiarch one, lib64 or lib? */
static int gpaste_typelib_ok(void) {
    struct utsname u;
    Str path;
    int ok = 0;
    size_t i;

    if (uname(&u) != 0) u.machine[0] = '\0';
    for (i = 0; i < 3 && !ok; i++) {
        str_init(&path);
        str_addz(&path, "/usr/lib");
        if (i == 0) {
            str_addc(&path, '/');
            str_addz(&path, u.machine);
            str_addz(&path, "-linux-gnu");
        } else if (i == 1) {
            str_addz(&path, "64");
        }
        str_addz(&path, "/girepository-1.0/GPaste-2.typelib");
        ok = file_exists(str_text(&path));
        str_free(&path);
    }
    return ok;
}

/* gpaste_tag -- newest upstream tag on that GNOME major (v50.7), falling back
 * to the newest tag overall if the major is not covered yet. 0 when neither
 * resolves. */
static int gpaste_tag(Str *out, const char *major) {
    Str want;
    int ok;

    str_init(&want);
    str_setz(&want, "v", major, ".", (const char *)NULL);
    ok = bld_newest_tag(out, GPASTE_REPO, want.p)
         || osr_github_latest_quiet(out, GPASTE_REPO);
    str_free(&want);
    return ok;
}

/* gpaste_remove_distro -- apt-get remove the installed distro GPaste
 * packages: they own the same D-Bus names, schema and extension UUID as the
 * build, and with two the Shell loads either copy. Only warns. */
static void gpaste_remove_distro(void) {
    /* Over 40 lines: query dpkg, then split its answer into an argv. */
    static const char *const names[] = { "gpaste-2",
                                         "libgpaste-2",
                                         "libgpaste-2-common",
                                         "gir1.2-gpaste-2",
                                         "gnome-shell-extension-gpaste",
                                         NULL };
    Str raw, installed;
    char *argv[10];
    size_t i, argc = 0, pos = 0;
    Line l;

    if (!osr_have_cmd("dpkg-query")) return;
    argv[argc++] = (char *)"dpkg-query";
    argv[argc++] = (char *)"-W";
    argv[argc++] = (char *)"-f";
    argv[argc++] = (char *)"${Package} ${Status}\n";
    for (i = 0; names[i] != NULL; i++) argv[argc++] = (char *)names[i];
    argv[argc] = NULL;

    str_init(&raw);
    (void)osr_run_capture(argv, &raw);
    str_init(&installed);
    while (next_line(str_text(&raw), raw.len, &pos, &l)) {
        static const char tail[] = " install ok installed";
        if (l.len > sizeof(tail) - 1
            && strncmp(l.start + l.len - (sizeof(tail) - 1), tail,
                       sizeof(tail) - 1)
                   == 0) {
            if (installed.len > 0) str_addc(&installed, ' ');
            str_add(&installed, l.start, l.len - (sizeof(tail) - 1));
        }
    }
    str_free(&raw);

    if (installed.len > 0) {
        char **rm = (char **)calloc(installed.len + 5, sizeof(char *));
        size_t n = 0;
        char *p = installed.p;
        if (rm == NULL) osr_die_oom();
        osr_infof("removing the distro GPaste (%s )", str_text(&installed));
        rm[n++] = (char *)"apt-get";
        rm[n++] = (char *)"remove";
        rm[n++] = (char *)"-y";
        while (*p != '\0') {
            while (*p == ' ') *p++ = '\0';
            if (*p == '\0') break;
            rm[n++] = p;
            while (*p != '\0' && *p != ' ') p++;
        }
        rm[n] = NULL;
        if (osr_run_root(rm) != 0)
            osr_warn(
                "could not remove the distro GPaste - the build may collide with it");
        free(rm);
    }
    str_free(&installed);
}

/* gpaste_clear_usr_local -- delete a GPaste installed under /usr/local, which
 * cannot find its typelib yet shadows the /usr build on PATH and in
 * XDG_DATA_DIRS. Every path GPaste installs carries "gpaste" in its name,
 * which keeps the delete narrow. */
static void gpaste_clear_usr_local(void) {
    static const char *const dirs[] = { "bin",     "libexec", "lib",
                                        "include", "share",   NULL };
    size_t i;

    if (access("/usr/local/bin/gpaste-client", X_OK) != 0) return;
    osr_info(
        "removing the earlier /usr/local GPaste (wrong prefix for the typelib)");
    for (i = 0; dirs[i] != NULL; i++) {
        Str path;
        char *argv[11];

        str_init(&path);
        str_addzz(&path, "/usr/local/", dirs[i], (const char *)NULL);
        if (dir_exists(str_text(&path))) {
            argv[0] = (char *)"find";
            argv[1] = path.p;
            argv[2] = (char *)"-iname";
            argv[3] = (char *)"*gpaste*";
            argv[4] = (char *)"-depth";
            argv[5] = (char *)"-exec";
            argv[6] = (char *)"rm";
            argv[7] = (char *)"-rf";
            argv[8] = (char *)"{}";
            argv[9] = (char *)"+";
            argv[10] = NULL;
            (void)osr_run_root_quiet(argv);
        }
        str_free(&path);
    }
}

/* provide_gpaste -- build GPaste from source on the branch matching
 * gnome-shell. It compares versions itself (§2), and counts an install whose
 * typelib is not findable as none, so a wrong-prefix box gets repaired.
 * -Dvapi=false drops valac; introspection stays on, since the extension
 * imports GPaste through it, and so does the X keybinder fallback. */
static int provide_gpaste(void) {
    /* Over 40 lines: resolve the tag, fetch, then meson in three steps. */
    static const char *const deps[] = { "build", "gpaste-build-deps", NULL };
    Str major, have, tag, tmp, tar_path, url, src, bld, pc, libdir, jobs;
    struct utsname u;
    char *argv[16];

    str_initv(&major, &have, &tag, (Str *)NULL);
    if (!tool_major(&major, "gnome-shell", "--version"))
        osr_die(
            "gnome-shell not found - GPaste is a GNOME Shell clipboard manager");

    /* Without its typelib the extension is dead, whatever the version. */
    if (gpaste_typelib_ok())
        (void)bld_tool_version(&have, "gpaste-client", "version");
    if (!gpaste_tag(&tag, str_text(&major))) {
        if (atol(str_text(&have)) != atol(str_text(&major)))
            osr_die("failed to resolve a GPaste release for GNOME Shell %s",
                    str_text(&major));
        osr_warnf("could not look up GPaste releases - keeping GPaste %s",
                  str_text(&have));
        str_freev(&major, &have, &tag, (Str *)NULL);
        return 1;
    }
    if (!bld_version_plan("GPaste", str_text(&have), bld_tag_bare(&tag))) {
        str_freev(&major, &have, &tag, (Str *)NULL);
        return 1;
    }
    osr_infof("building GPaste %s for GNOME Shell %s", str_text(&tag),
              str_text(&major));

    gpaste_remove_distro();
    gpaste_clear_usr_local();
    bld_pkg(deps);

    str_initv(&tmp, &tar_path, &url, &src, &bld, &pc, &libdir, &jobs,
              (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/gpaste.tar.gz", (const char *)NULL);
    str_addz(&url, "https://github.com/" GPASTE_REPO "/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to download GPaste %s", str_text(&tag));
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract GPaste %s", str_text(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/GPaste-", bld_tag_bare(&tag),
              (const char *)NULL);
    {
        Str meson;
        int ok;
        str_init(&meson);
        str_addzz(&meson, str_text(&src), "/meson.build", (const char *)NULL);
        ok = file_exists(str_text(&meson));
        str_free(&meson);
        if (!ok) {
            bld_rm_rf(str_text(&tmp));
            osr_die(
                "no meson.build in the GPaste tarball - its layout changed");
        }
    }
    str_addzz(&bld, str_text(&src), "/build", (const char *)NULL);

    /* The multiarch libdir only where the system has one: the typelib must
     * land beside the system's own. */
    if (uname(&u) == 0) {
        Str probe;
        str_init(&probe);
        str_addzz(&probe, "/usr/lib/", u.machine, "-linux-gnu",
                  (const char *)NULL);
        if (dir_exists(str_text(&probe))) {
            str_addzz(&libdir, "--libdir=lib/", u.machine, "-linux-gnu",
                      (const char *)NULL);
        }
        str_free(&probe);
    }

    bld_pkgconfig_env(&pc);
    {
        size_t n = 0;
        argv[n++] = (char *)"env";
        argv[n++] = pc.p;
        argv[n++] = (char *)"meson";
        argv[n++] = (char *)"setup";
        argv[n++] = bld.p;
        argv[n++] = src.p;
        argv[n++] = (char *)"--prefix=/usr";
        if (libdir.len > 0) argv[n++] = libdir.p;
        argv[n++] = (char *)"--buildtype=release";
        argv[n++] = (char *)"-Dvapi=false";
        argv[n++] = (char *)"-Ddbus-services-dir=/usr/share/dbus-1/services";
        argv[n++] = (char *)"-Dcontrol-center-keybindings-dir="
                            "/usr/share/gnome-control-center/keybindings";
        argv[n++] = (char *)"-Dsystemd-user-unit-dir=/usr/lib/systemd/user";
        argv[n] = NULL;
        if (osr_run(argv) != 0) {
            bld_rm_rf(str_text(&tmp));
            osr_die("GPaste meson configure failed");
        }
    }
    bld_build_jobs(&jobs);
    argv[0] = (char *)"meson";
    argv[1] = (char *)"compile";
    argv[2] = (char *)"-C";
    argv[3] = bld.p;
    argv[4] = (char *)"-j";
    argv[5] = jobs.p;
    argv[6] = NULL;
    if (osr_run(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("GPaste build failed");
    }
    argv[0] = (char *)"meson";
    argv[1] = (char *)"install";
    argv[2] = (char *)"-C";
    argv[3] = bld.p;
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("GPaste install failed");
    }
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    bld_rm_rf(str_text(&tmp));

    str_freev(&major, &have, &tag, &tmp, &tar_path, &url, &src, &bld, &pc,
              &libdir, &jobs, (Str *)NULL);
    if (!osr_have_cmd("gpaste-client"))
        osr_die("GPaste installed but gpaste-client is not on PATH");
    return 1;
}

/* --- the registry ---------------------------------------------------- */

const Builder bld_source[] = { { "provide_amneziavpn", provide_amneziavpn, 0,
                                 0 },
                               { "provide_gpaste", provide_gpaste, 1, 0 },
                               { NULL, NULL, 0, 0 } };
