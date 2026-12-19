/* lib/build_release.c -- builders for programs taken from their upstream
 * releases: a prebuilt asset for this arch where there is one, else a source
 * build, so the pkgmap row still names one method. yazi, chafa, ueberzugpp,
 * paru, zig, ghostty, wezterm, btop, lsd, fzf, fastfetch.
 *
 * A builder is static and reached through bld_release, the table at the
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

#include <unistd.h>

/* provide_yazi_bin -- Yazi from its prebuilt release .zip, which holds both
 * `yazi` (the TUI) and `ya` (the package CLI modules/yazi.c needs), falling
 * back to `cargo install` where there is no asset for this arch or the
 * download fails. The fallback lives in the builder so the pkgmap row still
 * resolves to one method. */
static int provide_yazi_bin(void) {
    static const char *const bins[] = { "yazi", "ya", NULL };
    const char *a = bld_arch();
    const char *target = NULL;
    Str tag, url;
    int ok = 0;

    if (strcmp(a, "x86_64") == 0)
        target = "x86_64-unknown-linux-gnu";
    else if (strcmp(a, "aarch64") == 0)
        target = "aarch64-unknown-linux-gnu";

    if (target == NULL) {
        osr_warnf("no yazi release binary for arch %s - falling back to cargo",
                  a);
    } else {
        str_initv(&tag, &url, (Str *)NULL);
        /* Quiet: an unreachable API means the cargo route, not the end. */
        if (osr_github_latest_quiet(&tag, "sxyazi/yazi")) { /* v26.5.6 */
            Str asset;
            str_init(&asset);
            str_setz(&asset, "yazi-", target, ".zip", (const char *)NULL);
            bld_gh_asset(&url, "sxyazi/yazi", &tag, str_text(&asset));
            str_free(&asset);
            ok = !bld_release_plan("yazi", "yazi", "--version",
                                   bld_tag_bare(&tag))
                 || bld_install_zip_bins(str_text(&url), bins);
        }
        str_freev(&tag, &url, (Str *)NULL);
        if (ok) return 1;
        osr_warnf(
            "yazi release binary unavailable (%s) - falling back to cargo",
            target);
    }
    /* Needs `rust` before `yazi` in the rice where a target can land here
     * (§4). osr_pkg_cargo carries its own §2 probe and message. */
    (void)osr_pkg_cargo("yazi", "yazi-fm"); /* the TUI */
    return osr_pkg_cargo("ya", "yazi-cli"); /* the `ya` plugin/package CLI */
}

/* --- chafa ---------------------------------------------------------------- */

int osr_chafa_ok(void) { return bld_tool_at_least("chafa", OSR_CHAFA_MIN); }

/* provide_chafa -- build chafa from the upstream release tarball, for the
 * targets whose chafa is older than OSR_CHAFA_MIN (yazi runs `chafa --probe
 * off`, and an older chafa exits on the option, leaving the preview blank).
 * Upstream ships source only. Compiles only when the chafa on PATH is not the
 * newest release; /usr/local/bin precedes /usr/bin, so it wins over an old
 * package. */
static int provide_chafa(void) {
    /* Over 40 lines: fetch, configure, make and install, each failing alone. */
    static const char *const deps[] = { "build", "chafa-build-deps", NULL };
    Str tag, tmp, tar_path, src, pc, jobs;
    char *argv[6];

    str_init(&tag);
    if (!bld_release_check(&tag, "hpjansson/chafa", "chafa", "chafa")) {
        str_free(&tag);
        return 1;
    }
    bld_pkg(deps);

    str_initv(&tmp, &tar_path, &src, &pc, &jobs, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/chafa.tar.xz", (const char *)NULL);
    {
        Str url, asset;
        str_initv(&url, &asset, (Str *)NULL);
        str_setz(&asset, "chafa-", bld_tag_bare(&tag), ".tar.xz",
                 (const char *)NULL);
        bld_gh_asset(&url, "hpjansson/chafa", &tag, str_text(&asset));
        str_free(&asset);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            bld_rm_rf(str_text(&tmp));
            osr_die("failed to download chafa %s", bld_tag_bare(&tag));
        }
        str_free(&url);
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract chafa %s", bld_tag_bare(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/chafa-", bld_tag_bare(&tag),
              (const char *)NULL);

    /* The dist tarball ships a generated ./configure: no autotools needed. */
    bld_pkgconfig_env(&pc);
    bld_jobs_flag(&jobs);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"./configure";
    argv[3] = (char *)"--prefix=/usr/local";
    argv[4] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("chafa build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = jobs.p;
    argv[2] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("chafa build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = (char *)"-C";
    argv[2] = src.p;
    argv[3] = (char *)"install";
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("chafa install failed");
    }
    /* libchafa lands in /usr/local/lib; refresh the loader cache so the binary
     * finds it on distros that do not scan that dir by default. */
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    bld_rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &src, &pc, &jobs, (Str *)NULL);
    return 1;
}

/* provide_ueberzugpp -- build Uberzug++, yazi's image preview on a graphical
 * session, from the upstream release tarball for the distros that package it
 * nowhere (Debian, Ubuntu, Fedora, Void, Alpine). Upstream installs the
 * binary `ueberzug` plus a `ueberzugpp` symlink, and yazi spawns exactly
 * `ueberzugpp`, hence the check at the end. -DENABLE_OPENCV=OFF loads images
 * through the far lighter libvips; X11 and Wayland outputs are both built. */
static int provide_ueberzugpp(void) {
    /* Over 40 lines: fetch, configure, build, install, each failing alone. */
    static const char *const deps[] = { "build", "cmake",
                                        "ueberzugpp-build-deps", NULL };
    Str tag, tmp, tar_path, src, bld, pc, jobs, cml;
    char *argv[13];

    str_init(&tag);
    if (!bld_release_check(&tag, "jstkdng/ueberzugpp", "ueberzugpp",
                           "ueberzugpp")) {
        str_free(&tag);
        return 1;
    }
    bld_pkg(deps);

    str_initv(&tmp, &tar_path, &src, &bld, &pc, &jobs, &cml, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/ueberzugpp.tar.gz",
              (const char *)NULL);
    {
        Str url;
        str_init(&url);
        str_addz(&url,
                 "https://github.com/jstkdng/ueberzugpp/archive/refs/tags/");
        str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            bld_rm_rf(str_text(&tmp));
            osr_die("failed to download ueberzugpp %s", str_text(&tag));
        }
        str_free(&url);
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract ueberzugpp %s", str_text(&tag));
    }
    str_addzz(&src, str_text(&tmp), "/ueberzugpp-", bld_tag_bare(&tag),
              (const char *)NULL);
    str_addzz(&cml, str_text(&src), "/CMakeLists.txt", (const char *)NULL);
    if (!file_exists(str_text(&cml))) {
        bld_rm_rf(str_text(&tmp));
        osr_die(
            "no CMakeLists.txt in the ueberzugpp tarball - its layout changed");
    }
    str_addzz(&bld, str_text(&src), "/build", (const char *)NULL);

    bld_pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"cmake";
    argv[3] = (char *)"-S";
    argv[4] = src.p;
    argv[5] = (char *)"-B";
    argv[6] = bld.p;
    argv[7] = (char *)"-DCMAKE_BUILD_TYPE=Release";
    argv[8] = (char *)"-DCMAKE_INSTALL_PREFIX=/usr/local";
    argv[9] = (char *)"-DENABLE_OPENCV=OFF";
    argv[10] = (char *)"-DENABLE_X11=ON";
    argv[11] = (char *)"-DENABLE_WAYLAND=ON";
    argv[12] = NULL;
    if (osr_run(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("ueberzugpp cmake configure failed");
    }
    bld_build_jobs(&jobs);
    {
        Str par;
        str_init(&par);
        str_addzz(&par, "CMAKE_BUILD_PARALLEL_LEVEL=", str_text(&jobs),
                  (const char *)NULL);
        argv[0] = (char *)"env";
        argv[1] = par.p;
        argv[2] = (char *)"cmake";
        argv[3] = (char *)"--build";
        argv[4] = bld.p;
        argv[5] = NULL;
        if (osr_run(argv) != 0) {
            str_free(&par);
            bld_rm_rf(str_text(&tmp));
            osr_die("ueberzugpp build failed");
        }
        str_free(&par);
    }
    argv[0] = (char *)"cmake";
    argv[1] = (char *)"--install";
    argv[2] = bld.p;
    argv[3] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("ueberzugpp install failed");
    }
    argv[0] = (char *)"ldconfig";
    argv[1] = NULL;
    (void)osr_run_root_quiet(argv);
    bld_rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &src, &bld, &pc, &jobs, &cml, (Str *)NULL);
    if (!osr_have_cmd("ueberzugpp"))
        osr_die(
            "ueberzugpp installed but not on PATH - yazi spawns it by that exact name");
    return 1;
}

/* provide_paru -- bootstrap the paru AUR helper, the one AUR package that
 * cannot come from an AUR helper: clone its PKGBUILD and makepkg it as
 * OSR_USER (makepkg refuses root). Arch only. */
static int provide_paru(void) {
    static const char *const deps[] = { "build", "git", NULL };
    Str repo;
    char *argv[7];

    bld_pkg(deps);
    str_init(&repo);
    str_addzz(&repo, osr_tmpdir(), "/osr-paru-build", (const char *)NULL);

    (void)osr_rm_rf_user(repo.p);
    argv[0] = (char *)"git";
    argv[1] = (char *)"clone";
    argv[2] = (char *)"--depth";
    argv[3] = (char *)"1";
    argv[4] = (char *)"https://aur.archlinux.org/paru.git";
    argv[5] = repo.p;
    argv[6] = NULL;
    if (osr_run_user(argv) != 0) osr_die("failed to clone paru AUR repo");

    argv[0] = (char *)"makepkg";
    argv[1] = (char *)"-si";
    argv[2] = (char *)"--needed";
    argv[3] = (char *)"--noconfirm";
    argv[4] = NULL;
    if (bld_run_in_dir(str_text(&repo), AS_USER, argv) != 0) {
        (void)osr_rm_rf_user(repo.p);
        osr_die("paru build failed");
    }
    (void)osr_rm_rf_user(repo.p);
    str_free(&repo);
    return 1;
}

/* --- zig -------------------------------------------------------------------
 * Zig needs its lib/ beside the binary, so the tarball is unpacked whole into
 * /usr/local/zig-<version> and symlinked. The URL is read out of index.json
 * rather than composed: the asset naming changed between releases
 * (zig-<arch>-linux on 0.15+, zig-linux-<arch> before). */

/* zig_candidates -- the tarball URLs for arch m in index.json, one per line
 * in index order (newest release first), matching
 *   grep -oE 'https://ziglang\.org/download/[0-9][0-9.]+/[^"]+\.tar\.xz'
 *   | grep -E "zig-(<m>-linux|linux-<m>)-"
 * `[^"]+` crosses neither a quote nor a newline, and the match is leftmost-
 * longest: the last `.tar.xz` in such a run ends it. */
static void zig_candidates(Str *out, const char *json, const char *m) {
    /* Over 40 lines: the grep pipeline above, spelled out by hand. */
    static const char base[] = "https://ziglang.org/download/";
    const size_t blen = sizeof(base) - 1;
    const char *p = json;
    Str new_style, old_style;

    str_init(&new_style);
    str_addzz(&new_style, "zig-", m, "-linux-", (const char *)NULL);
    str_init(&old_style);
    str_addzz(&old_style, "zig-linux-", m, "-", (const char *)NULL);
    str_reset(out);

    while ((p = strstr(p, base)) != NULL) {
        const char *q = p + blen;
        const char *run, *end, *hit, *last = NULL;

        if (*q < '0' || *q > '9') {
            p = q;
            continue;
        } /* [0-9] */
        while ((*q >= '0' && *q <= '9') || *q == '.') q++; /* [0-9.]+ */
        if (*q != '/') {
            p = q;
            continue;
        }
        run = q + 1;
        for (end = run; *end != '\0' && *end != '"' && *end != '\n'; end++);
        for (hit = run; (hit = strstr(hit, ".tar.xz")) != NULL; hit++) {
            if (hit + 7 > end) break;
            if (hit > run) last = hit; /* [^"]+ is one or more */
        }
        if (last == NULL) {
            p = run;
            continue;
        }
        if (bld_has_text(p, (size_t)(last + 7 - p), str_text(&new_style))
            || bld_has_text(p, (size_t)(last + 7 - p), str_text(&old_style))) {
            str_add(out, p, (size_t)(last + 7 - p));
            str_addc(out, '\n');
        }
        p = last + 7;
    }
    str_freev(&new_style, &old_style, (Str *)NULL);
}

/* zig_url_version -- the version out of the URL's last `/download/<version>/`
 * segment; 0 when there is none. */
static int zig_url_version(Str *out, const char *url) {
    static const char seg[] = "/download/";
    const char *p = url, *hit = NULL, *start, *q;

    while ((p = strstr(p, seg)) != NULL) {
        hit = p;
        p += sizeof(seg) - 1;
    }
    if (hit == NULL) return 0;
    start = hit + sizeof(seg) - 1;
    if (*start < '0' || *start > '9') return 0;
    for (q = start; (*q >= '0' && *q <= '9') || *q == '.'; q++);
    if (*q != '/') return 0;
    str_reset(out);
    str_add(out, start, (size_t)(q - start));
    return 1;
}

int osr_build_zig(const char *want) {
    /* Over 40 lines: resolve, pick, then download and unpack as root. */
    static const char *const xz[] = { "xz", NULL };
    const char *a = bld_arch();
    const char *m;
    Str json, cands, url, ver, dir, exe;
    size_t pos = 0;
    Line line;
    int picked = 0;

    if (osr_theme_only()) return osr_theme_only_skip("provide_zig");

    if (strcmp(a, "x86_64") == 0)
        m = "x86_64";
    else if (strcmp(a, "aarch64") == 0)
        m = "aarch64";
    else {
        osr_die("no zig tarball for arch %s", a);
        return 0;
    }

    bld_pkg(xz); /* the tarball is .tar.xz, §1a */

    str_initv(&json, &cands, &url, (Str *)NULL);
    (void)osr_fetch_buffer(&json, "https://ziglang.org/download/index.json");
    zig_candidates(&cands, str_text(&json), m);
    str_free(&json);

    /* `grep "/$want/" | head -n 1`, or plain `head -n 1` for the newest. */
    while (!picked && next_line(str_text(&cands), cands.len, &pos, &line)) {
        if (want != NULL && *want != '\0') {
            Str pat;
            int hit;
            str_init(&pat);
            str_addzz(&pat, "/", want, "/", (const char *)NULL);
            hit = bld_has_text(line.start, line.len, str_text(&pat));
            str_free(&pat);
            if (!hit) continue;
        }
        str_add(&url, line.start, line.len);
        picked = 1;
    }
    str_free(&cands);
    if (!picked)
        osr_die("no zig tarball found (version='%s', arch=%s)",
                (want != NULL && *want != '\0') ? want : "latest", m);

    str_init(&ver);
    if (!zig_url_version(&ver, str_text(&url))) str_addz(&ver, str_text(&url));
    str_init(&dir);
    str_addzz(&dir, "/usr/local/zig-", str_text(&ver), (const char *)NULL);
    str_init(&exe);
    str_addzz(&exe, str_text(&dir), "/zig", (const char *)NULL);

    (void)bld_release_plan("zig", "zig", "version", str_text(&ver));
    if (access(str_text(&exe), X_OK) != 0) {
        Str tmp, tar_path;

        str_initv(&tmp, &tar_path, (Str *)NULL);
        if (!bld_make_tmp_dir(&tmp))
            osr_die("failed to create a temporary directory");
        str_addzz(&tar_path, str_text(&tmp), "/zig.tar.xz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            bld_rm_rf(str_text(&tmp));
            osr_die("failed to download %s", str_text(&url));
        }
        (void)osr_mkdir_p_root(dir.p);
        if (!bld_unpack_root(tar_path.p, dir.p, 1)) {
            bld_rm_rf(str_text(&tmp));
            osr_die("failed to extract zig %s", str_text(&ver));
        }
        bld_rm_rf(str_text(&tmp));
        str_freev(&tmp, &tar_path, (Str *)NULL);
    }
    bld_link_bin(exe.p, "zig");

    str_freev(&url, &ver, &dir, &exe, (Str *)NULL);
    return 1;
}

/* provide_zig -- osr_build_zig for the pkgmap row: $ZIG_VERSION, or the
 * newest stable. */
static int provide_zig(void) {
    return osr_build_zig(env_str("ZIG_VERSION", ""));
}

/* --- ghostty --------------------------------------------------------------
 * A prebuilt community binary where one exists
 * (https://ghostty.org/docs/install/binary), else the Zig source build. */

/* provide_ghostty_copr -- Fedora community binary via COPR
 * (scottames/ghostty). */
static int provide_ghostty_copr(void) {
    static const char *const deps[] = { "dnf-plugins-core",
                                        NULL }; /* dnf copr */
    char *argv[6];
    int rc;

    bld_pkg(deps);
    argv[0] = (char *)"dnf";
    argv[1] = (char *)"copr";
    argv[2] = (char *)"enable";
    argv[3] = (char *)"-y";
    argv[4] = (char *)"scottames/ghostty";
    argv[5] = NULL;
    (void)osr_run_root(argv);
    argv[0] = (char *)"dnf";
    argv[1] = (char *)"install";
    argv[2] = (char *)"-y";
    argv[3] = (char *)"ghostty";
    argv[4] = NULL;
    rc = osr_run_root(argv);
    if (rc != 0) osr_die("ghostty COPR install failed (exit %d)", rc);
    return 1;
}

/* provide_ghostty_deb -- the Debian/Ubuntu community .deb through the
 * mkasberg/ghostty-ubuntu installer, which detects release and arch itself.
 * It needs bash and root, so this is `<fetch> | as_root bash`, not the
 * as_user pipe the script: provider uses. */
static int provide_ghostty_deb(void) {
    static const char url[] =
        "https://raw.githubusercontent.com/mkasberg/ghostty-ubuntu/HEAD/install.sh";
    static const char *const deps[] = { "bash", NULL };
    const char *backend;
    char *argv[2];
    int fds[2];
    pid_t dl;
    int rc;

    if (!osr_have_cmd("bash")) bld_pkg(deps);
    backend = osr_fetch_ensure();
    if (*backend == '\0')
        osr_die("no downloader found (need curl, wget, or busybox)");
    if (pipe(fds) != 0) osr_die("ghostty-ubuntu install failed (exit 1)");
    dl = osr_fetch_child(backend, url, fds[1]);
    close(fds[1]);
    if (dl < 0) {
        close(fds[0]);
        osr_die("ghostty-ubuntu install failed (exit 1)");
    }
    argv[0] = (char *)"bash";
    argv[1] = NULL;
    rc = osr_run_root_in(argv, fds[0]);
    close(fds[0]);
    (void)osr_wait(dl);
    if (rc != 0) osr_die("ghostty-ubuntu install failed (exit %d)", rc);
    return 1;
}

/* provide_ghostty -- build Ghostty from source with the exact Zig version
 * its source tree pins; the fallback for targets with no native package and
 * no community binary (older Debian/Ubuntu, Alpine). A full Zig compile, so a
 * real-desktop concern (§9), not part of the container matrix. */
static int provide_ghostty(void) {
    /* Over 40 lines: fetch, read the pinned Zig, install it, then build. */
    static const char *const deps[] = { "build",          "gtk4-dev",
                                        "libadwaita-dev", "gettext",
                                        "pkg-config",     NULL };
    Str tag, tmp, tar_path, src, zigver, pc;
    const char *ver;
    char *argv[8];
    char *pinned;
    size_t len;

    str_init(&tag);
    if (!bld_release_check(&tag, "ghostty-org/ghostty", "ghostty", "ghostty")) {
        str_free(&tag);
        return 1;
    }
    bld_pkg(deps);
    ver = bld_tag_bare(&tag);

    str_initv(&tmp, &tar_path, &src, &zigver, &pc, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/ghostty.tar.gz", (const char *)NULL);
    {
        Str url;
        str_init(&url);
        str_addz(&url, "https://release.files.ghostty.org/");
        str_addzz(&url, ver, "/ghostty-", ver, ".tar.gz", (const char *)NULL);
        if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
            bld_rm_rf(str_text(&tmp));
            osr_die("failed to download ghostty %s", ver);
        }
        str_free(&url);
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract ghostty");
    }
    str_addzz(&src, str_text(&tmp), "/ghostty-", ver, (const char *)NULL);

    /* `tr -d '[:space:]' <.zig-version`; absent, osr_build_zig takes the
     * newest stable. */
    {
        Str vpath;
        str_init(&vpath);
        str_addzz(&vpath, str_text(&src), "/.zig-version", (const char *)NULL);
        pinned = slurp(str_text(&vpath), &len);
        str_free(&vpath);
    }
    if (pinned != NULL) {
        size_t i;
        for (i = 0; i < len; i++) {
            if (!is_space(pinned[i])) str_addc(&zigver, pinned[i]);
        }
        free(pinned);
    }
    if (!osr_build_zig(str_text(&zigver))) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to install the zig ghostty pins");
    }

    bld_pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = (char *)"zig";
    argv[3] = (char *)"build";
    argv[4] = (char *)"-p";
    argv[5] = (char *)"/usr";
    argv[6] = (char *)"-Doptimize=ReleaseFast";
    argv[7] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_ROOT, argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("ghostty build failed");
    }
    bld_rm_rf(str_text(&tmp));
    str_freev(&tag, &tmp, &tar_path, &src, &zigver, &pc, (Str *)NULL);
    return 1;
}

/* provide_wezterm -- build WezTerm from source, the route upstream documents
 * and the one recipe for every distro: no AppImage or flatpak. A full Rust
 * compile, so a real-desktop concern (§9). Needs `rust` before `wezterm` in
 * the rice (§4); the build deps come from the repo's own ./get-deps, which
 * knows every distro. */
static int provide_wezterm(void) {
    /* Over 40 lines: clone, get-deps, build and install, each failing alone. */
    static const char *const deps[] = { "build", "git", NULL };
    static const char *const bins[] = { "wezterm", "wezterm-gui",
                                        "wezterm-mux-server", NULL };
    Str cargo, src, cargo_tmpl, pc, path_env, rustup, cargo_home, from, to;
    char *argv[9];
    size_t i;

    bld_pkg(deps);
    str_init(&cargo);
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    if (!file_is_exec(cargo.p))
        osr_die("cargo not found - install 'rust' before wezterm");

    /* A failed build keeps the checkout, so a retry resumes instead of
     * compiling from scratch; only a successful install removes it. */
    str_init(&src);
    str_addzz(&src, osr_tmpdir(), "/osr-wezterm-src", (const char *)NULL);
    str_init(&cargo_tmpl);
    str_addzz(&cargo_tmpl, str_text(&src), "/Cargo.toml", (const char *)NULL);
    if (file_exists(str_text(&cargo_tmpl))) {
        osr_infof(
            "reusing the existing wezterm checkout (%s) - rebuild is incremental",
            str_text(&src));
    } else {
        (void)osr_rm_rf_user(src.p);
        /* --branch=main as upstream documents; the submodules are vendored
         * deps, not optional. */
        argv[0] = (char *)"git";
        argv[1] = (char *)"clone";
        argv[2] = (char *)"--depth=1";
        argv[3] = (char *)"--branch=main";
        argv[4] = (char *)"--recursive";
        argv[5] = (char *)"https://github.com/wezterm/wezterm.git";
        argv[6] = src.p;
        argv[7] = NULL;
        if (osr_run_user(argv) != 0) osr_die("failed to clone wezterm");
    }
    argv[0] = (char *)"git";
    argv[1] = (char *)"submodule";
    argv[2] = (char *)"update";
    argv[3] = (char *)"--init";
    argv[4] = (char *)"--recursive";
    argv[5] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_USER, argv) != 0)
        osr_die("wezterm submodule checkout failed");

    /* get-deps runs as root but ends with `rustc --version`, and the toolchain
     * is OSR_USER's (§8): sudo resets PATH, and the rustup shims would read
     * root's empty RUSTUP_HOME ("could not choose a version of rustc to
     * run"). So all three point at OSR_USER's toolchain. */
    str_initv(&path_env, &rustup, &cargo_home, (Str *)NULL);
    str_addzz(&path_env, "PATH=", osr_mod_home(),
              "/.cargo/bin:", env_str("PATH", ""), (const char *)NULL);
    str_addzz(&rustup, "RUSTUP_HOME=", osr_mod_home(), "/.rustup",
              (const char *)NULL);
    str_addzz(&cargo_home, "CARGO_HOME=", osr_mod_home(), "/.cargo",
              (const char *)NULL);
    argv[0] = (char *)"env";
    argv[1] = path_env.p;
    argv[2] = rustup.p;
    argv[3] = cargo_home.p;
    argv[4] = (char *)"./get-deps";
    argv[5] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_ROOT, argv) != 0)
        osr_die("wezterm get-deps failed");

    str_init(&pc);
    bld_pkgconfig_env(&pc);
    argv[0] = (char *)"env";
    argv[1] = pc.p;
    argv[2] = cargo.p;
    argv[3] = (char *)"build";
    argv[4] = (char *)"--release";
    argv[5] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_USER, argv) != 0)
        osr_die("wezterm build failed (checkout kept at %s - rerun to resume)",
                str_text(&src));

    str_initv(&from, &to, (Str *)NULL);
    for (i = 0; bins[i] != NULL; i++) {
        str_setz(&from, str_text(&src), "/target/release/", bins[i],
                 (const char *)NULL);
        str_setz(&to, "/usr/local/bin/", bins[i], (const char *)NULL);
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0755";
        argv[3] = from.p;
        argv[4] = to.p;
        argv[5] = NULL;
        if (osr_run_root(argv) != 0) osr_die("failed to install %s", bins[i]);
    }

    /* Cosmetic: a missing desktop entry or icon only warns. */
    str_setz(&from, str_text(&src), "/assets/wezterm.desktop",
             (const char *)NULL);
    if (file_exists(str_text(&from))) {
        argv[0] = (char *)"install";
        argv[1] = (char *)"-Dm";
        argv[2] = (char *)"0644";
        argv[3] = from.p;
        argv[4] = (char *)LOCAL_APPS_DIR "/org.wezfurlong.wezterm.desktop";
        argv[5] = NULL;
        if (osr_run_root(argv) != 0)
            osr_warn("failed to install the wezterm desktop entry");
        str_setz(&from, str_text(&src), "/assets/icon/terminal.png",
                 (const char *)NULL);
        argv[3] = from.p;
        argv[4] = (char *)"/usr/local/share/icons/hicolor/128x128/apps/"
                          "org.wezfurlong.wezterm.png";
        if (osr_run_root(argv) != 0)
            osr_warn("failed to install the wezterm icon");
    }
    (void)osr_rm_rf_user(src.p);

    str_freev(&cargo, &src, &cargo_tmpl, &pc, &path_env, &rustup, &cargo_home,
              &from, &to, (Str *)NULL);
    return 1;
}

/* provide_btop_tarball -- btop from its static musl release tarball, for the
 * releases that package none (bullseye). */
static int provide_btop_tarball(void) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    Str tag, asset, url;
    const char *a = bld_arch_map(names, "btop");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "aristocratos/btop", "btop", "btop")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "btop-", a, "-unknown-linux-musl.tar.gz",
             (const char *)NULL);
    bld_gh_asset(&url, "aristocratos/btop", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "btop");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

int osr_lsd_ok(void) {
    Str have;
    int ok;
    str_init(&have);
    ok = bld_tool_version_2(&have, "lsd");
    str_free(&have);
    return ok;
}

/* provide_lsd_tarball -- lsd from its release .tar.gz, for a dpkg too old
 * for its .deb. */
static int provide_lsd_tarball(void) {
    static const char *const names[] = { "x86_64", "x86_64-unknown-linux-gnu",
                                         "aarch64", "aarch64-unknown-linux-gnu",
                                         NULL };
    Str tag, asset, url;
    const char *a = bld_arch_map(names, "lsd");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "lsd-rs/lsd", "lsd", "lsd")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "lsd-", str_text(&tag), "-", a, ".tar.gz",
             (const char *)NULL);
    bld_gh_asset(&url, "lsd-rs/lsd", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "lsd");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* --- fzf ------------------------------------------------------------------ */

int osr_fzf_ok(void) { return bld_tool_at_least("fzf", OSR_FZF_MIN); }

int osr_clang_format_ok(void) {
    return bld_tool_at_least("clang-format", OSR_LLVM_MAJOR);
}

int osr_llvm_ok(void) {
    return bld_tool_at_least("clang", OSR_LLVM_MAJOR) && osr_clang_format_ok();
}

/* provide_fzf -- fzf from its upstream release tarball, for the releases
 * whose fzf is older than OSR_FZF_MIN (zsh's up-arrow picker draws with
 * --gutter, and an older fzf exits on it). A static Go binary, so it also
 * suits musl; /usr/local/bin precedes /usr/bin, so it wins over an old
 * package. */
static int provide_fzf(void) {
    /* fzf's asset arch is Go's (amd64/arm64/armv7), not uname's. */
    static const char *const names[] = { "x86_64", "amd64", "aarch64", "arm64",
                                         "armv7l", "armv7", NULL };
    Str tag, asset, url;
    const char *a = bld_arch_map(names, "fzf");
    int ok;

    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "junegunn/fzf", "fzf", "fzf")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "fzf-", bld_tag_bare(&tag), "-linux_", a, ".tar.gz",
             (const char *)NULL); /* fzf-0.74.3-linux_amd64 */
    bld_gh_asset(&url, "junegunn/fzf", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "fzf");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* fastfetch_arch -- this arch as fastfetch's assets spell it (amd64, but
 * aarch64 and armv7l), NULL for one it does not name. */
static const char *fastfetch_arch(void) {
    const char *a = bld_arch();
    if (strcmp(a, "x86_64") == 0) return "amd64";
    if (strcmp(a, "aarch64") == 0) return "aarch64";
    if (strcmp(a, "armv7l") == 0) return "armv7l";
    return NULL;
}

/* provide_fastfetch_tarball -- fastfetch from its release .tar.gz, for a
 * dpkg too old for its .deb. No armv7l tarball. */
static int provide_fastfetch_tarball(void) {
    Str tag, asset, url;
    const char *a = fastfetch_arch();
    int ok;

    if (a == NULL || strcmp(a, "armv7l") == 0)
        osr_die("no fastfetch tarball for arch %s", bld_arch());
    str_initv(&tag, &asset, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "fastfetch-cli/fastfetch", "fastfetch",
                           "fastfetch")) {
        str_freev(&tag, &asset, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&asset, "fastfetch-linux-", a, ".tar.gz", (const char *)NULL);
    bld_gh_asset(&url, "fastfetch-cli/fastfetch", &tag, str_text(&asset));
    ok = osr_install_tarball_bin(str_text(&url), "fastfetch");
    str_freev(&tag, &asset, &url, (Str *)NULL);
    return ok;
}

/* provide_fastfetch_deb -- fastfetch from its official .deb, on the
 * Debian/Ubuntu releases that do not package it; an arch fastfetch does not
 * name takes dpkg's spelling. */
static int provide_fastfetch_deb(void) {
    Str tag, deb, url;
    const char *a = fastfetch_arch();
    int ok;

    if (a == NULL) a = bld_arch_deb();
    str_initv(&tag, &deb, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "fastfetch-cli/fastfetch", "fastfetch",
                           "fastfetch")) {
        str_freev(&tag, &deb, &url, (Str *)NULL);
        return 1;
    }
    str_addzz(&deb, "fastfetch-linux-", a, ".deb", (const char *)NULL);
    bld_gh_asset(&url, "fastfetch-cli/fastfetch", &tag, str_text(&deb));
    ok = bld_install_local_deb(str_text(&url), str_text(&deb), "fastfetch");
    str_freev(&tag, &deb, &url, (Str *)NULL);
    return ok;
}

/* provide_lsd_deb -- lsd from its official prebuilt .deb, for the Debian/Ubuntu
 * releases too old to ship it natively (jammy). glibc build, not -musl. */
static int provide_lsd_deb(void) {
    Str tag, deb, url;
    int ok;

    str_initv(&tag, &deb, &url, (Str *)NULL);
    if (!bld_release_check(&tag, "lsd-rs/lsd", "lsd", "lsd")) {
        str_freev(&tag, &deb, &url, (Str *)NULL);
        return 1;
    }
    str_setz(&deb, "lsd_", bld_tag_bare(&tag), "_", bld_arch_deb(), ".deb",
             (const char *)NULL); /* lsd_1.2.0_amd64.deb */
    bld_gh_asset(&url, "lsd-rs/lsd", &tag, str_text(&deb));
    ok = bld_install_local_deb(str_text(&url), str_text(&deb), "lsd");
    str_freev(&tag, &deb, &url, (Str *)NULL);
    return ok;
}

/* --- the registry ---------------------------------------------------- */

const Builder bld_release[] = {
    { "provide_yazi_bin", provide_yazi_bin, 1, 0 },
    { "provide_chafa", provide_chafa, 1, 0 },
    { "provide_ueberzugpp", provide_ueberzugpp, 1, 0 },
    { "provide_paru", provide_paru, 0, 0 },
    { "provide_zig", provide_zig, 1, 0 },
    { "provide_ghostty_copr", provide_ghostty_copr, 0, 0 },
    { "provide_ghostty_deb", provide_ghostty_deb, 0, 0 },
    { "provide_ghostty", provide_ghostty, 1, 0 },
    { "provide_wezterm", provide_wezterm, 0, 0 },
    { "provide_btop_tarball", provide_btop_tarball, 1, 0 },
    { "provide_lsd_tarball", provide_lsd_tarball, 1, 0 },
    { "provide_fzf", provide_fzf, 1, 0 },
    { "provide_fastfetch_tarball", provide_fastfetch_tarball, 1, 0 },
    { "provide_fastfetch_deb", provide_fastfetch_deb, 1, 0 },
    { "provide_lsd_deb", provide_lsd_deb, 1, 0 },
    { NULL, NULL, 0, 0 }
};
