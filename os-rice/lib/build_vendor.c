/* lib/build_vendor.c -- builders that add a vendor's own package repository
 * (so the system's upgrades keep the app current), run a vendor script or
 * copy a program, and LLVM (apt.llvm.org, else its release tarball).
 *
 * A builder is static and reached through bld_vendor, the table at the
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

/* provide_proteus -- build the theme and wallpaper picker from this repo's
 * Rust crate (../proteus, beside config/) into $OSR_HOME/.local/bin. It
 * reads this repo's themes, so source is the only route. The rust
 * module runs first where there is no cargo (§4). */
static int provide_proteus(void) {
    Str cargo, src, manifest, root;
    char *argv[9];
    int rc;

    str_init(&cargo);
    str_addzz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", (const char *)NULL);
    if (!file_is_exec(cargo.p))
        osr_die("cargo not found for proteus - install 'rust' before proteus");

    str_init(&src);
    str_addzz(&src, osr_mod_dotfiles(), "/../proteus", (const char *)NULL);
    str_init(&manifest);
    str_addzz(&manifest, str_text(&src), "/Cargo.toml", (const char *)NULL);
    if (!file_exists(str_text(&manifest)))
        osr_die("proteus sources not found at %s", str_text(&src));

    osr_infof("building proteus from %s", str_text(&src));
    /* --locked: the Cargo.lock this repo was tested against. */
    str_init(&root);
    str_addzz(&root, osr_mod_home(), "/.local", (const char *)NULL);
    argv[0] = cargo.p;
    argv[1] = (char *)"install";
    argv[2] = (char *)"--locked";
    argv[3] = (char *)"--path";
    argv[4] = src.p;
    argv[5] = (char *)"--root";
    argv[6] = root.p;
    argv[7] = (char *)"--force";
    argv[8] = NULL;
    rc = osr_run_user(argv);
    if (rc != 0) osr_die("proteus build failed (exit %d)", rc);

    str_freev(&cargo, &src, &manifest, &root, (Str *)NULL);
    return 1;
}

/* apt_get -- `DEBIAN_FRONTEND=noninteractive apt-get <verb> -y -q [pkg]` as
 * root; its exit status. */
static int apt_get(const char *verb, const char *pkg) {
    char *argv[8];
    size_t n = 0;

    argv[n++] = (char *)"env";
    argv[n++] = (char *)"DEBIAN_FRONTEND=noninteractive";
    argv[n++] = (char *)"apt-get";
    argv[n++] = (char *)verb;
    argv[n++] = (char *)"-y";
    argv[n++] = (char *)"-q";
    if (pkg != NULL) argv[n++] = (char *)pkg;
    argv[n] = NULL;
    return osr_run_root(argv);
}

/* apt_vendor_repo -- add a vendor's apt repository and refresh the index: its
 * key from key_url as /etc/apt/keyrings/<name>.asc (.gpg for a binary key:
 * told apart by content, as vendors serve armored keys as .gpg too),
 * and /etc/apt/sources.list.d/<name>.list holding `deb [<opts>signed-by=<key>]
 * <source>` unless a list already describes uri. opts is "" or ends in a
 * space. $OSR_APT_DIR stands in for /etc/apt. Dies when the key cannot be
 * fetched.
 *
 * signed-by= scopes the key to this one repo, and apt reads an armored key by
 * its extension, so no gpg is needed. A second list for a repo, with a second
 * signed-by, is fatal to apt 3.0, hence the uri check. */
static void apt_vendor_repo(const char *name, const char *key_url,
                            const char *uri, const char *opts,
                            const char *source) {
    const char *etc = env_str("OSR_APT_DIR", "/etc/apt");
    Str tmp, key, list, line;
    char *argv[6];
    char *body;
    size_t len = 0;
    int armored;

    str_initv(&tmp, &key, &list, &line, (Str *)NULL);
    str_setz(&list, etc, "/sources.list.d/", name, ".list", (const char *)NULL);
    if (!bld_make_tmp_file(&tmp)) osr_die("failed to create a temporary file");
    osr_infof("adding the %s apt repository", name);
    if (!osr_fetch_download(key_url, tmp.p, 0)) {
        (void)unlink(str_text(&tmp));
        osr_die("failed to download the %s signing key", name);
    }
    body = slurp(tmp.p, &len);
    armored = body != NULL && len >= 10 && memcmp(body, "-----BEGIN", 10) == 0;
    free(body);
    str_setz(&key, etc, "/keyrings/", name, armored ? ".asc" : ".gpg",
             (const char *)NULL);
    argv[0] = (char *)"install";
    argv[1] = (char *)"-Dm";
    argv[2] = (char *)"0644";
    argv[3] = tmp.p;
    argv[4] = key.p;
    argv[5] = NULL;
    (void)osr_run_root(argv);
    (void)unlink(str_text(&tmp));

    if (!osr_apt_repo_configured(uri, list.p)) {
        str_setz(&line, "deb [", opts, "signed-by=", key.p, "] ", source, "\n",
                 (const char *)NULL);
        (void)osr_write_root(list.p, str_text(&line));
    }
    if (apt_get("update", NULL) != 0)
        osr_warnf("apt-get update failed after adding the %s repository - "
                  "trying the install anyway",
                  name);
    str_freev(&tmp, &key, &list, &line, (Str *)NULL);
}

/* dnf_vendor_repo -- add a vendor's rpm repository at baseurl, its packages
 * checked against the key at key_url, and refresh the index. $OSR_YUM_DIR
 * stands in for /etc/yum.repos.d. Dies when the file cannot be written. */
static void dnf_vendor_repo(const char *name, const char *key_url,
                            const char *baseurl) {
    Str path, body;

    str_initv(&path, &body, (Str *)NULL);
    str_setz(&path, env_str("OSR_YUM_DIR", "/etc/yum.repos.d"), "/", name,
             ".repo", (const char *)NULL);
    if (!file_exists(str_text(&path))) {
        osr_infof("adding the %s dnf repository", name);
        str_setz(&body, "[", name, "]\nname=", name, "\nbaseurl=", baseurl,
                 "\nenabled=1\ngpgcheck=1\ngpgkey=", key_url, "\n",
                 (const char *)NULL);
        if (!osr_write_root(str_text(&path), str_text(&body)))
            osr_die("failed to write %s", str_text(&path));
        osr_pkg_refresh(); /* versions are looked up in dnf's cache alone */
    }
    str_freev(&path, &body, (Str *)NULL);
}

/* apt_install_from -- `apt-get install` one package from a repo just added,
 * dying on failure. */
static void apt_install_from(const char *pkg) {
    int rc = apt_get("install", pkg);
    if (rc != 0) osr_die("failed to install %s (exit %d)", pkg, rc);
}

/* provide_yandex_browser -- Yandex Browser on Debian/Ubuntu from the vendor's
 * own apt repo, the route the vendor documents. A repo and not the one-off
 * .deb: the .deb writes the same source list in its postinst anyway, so adding
 * it up front is the same end state with apt-managed updates from the first
 * run. amd64-only: the repo declares i386 but ships an empty index for it.
 * Fedora has the vendor's rpm repo, with no list to hand over. */
static int provide_yandex_browser(void) {
    if (strcmp(bld_arch(), "x86_64") != 0)
        osr_die("Yandex publishes no Linux %s browser build (amd64 only)",
                bld_arch());

    if (strcmp(osr_mod_pkg(), "dnf") == 0) {
        dnf_vendor_repo(
            "yandex-browser",
            "https://repo.yandex.ru/yandex-browser/YANDEX-BROWSER-KEY.GPG",
            "https://repo.yandex.ru/yandex-browser/rpm/stable/x86_64");
        if (!osr_pkg_native_install("yandex-browser-stable")) return 0;
        bld_link_bin("/usr/bin/yandex-browser-stable", "yandex-browser");
        return 1;
    }

    apt_vendor_repo(
        "yandex-browser",
        "https://repo.yandex.ru/yandex-browser/YANDEX-BROWSER-KEY.GPG",
        "repo.yandex.ru/yandex-browser", "arch=amd64 ",
        "https://repo.yandex.ru/yandex-browser/deb stable main");
    apt_install_from("yandex-browser-stable");

    /* lib/pkg.c probes `command -v yandex-browser` (§4); the package installs
     * yandex-browser-stable. */
    bld_link_bin("/usr/bin/yandex-browser-stable", "yandex-browser");

    /* The postinst wrote the vendor's own list for this repo with another
     * signed-by, which apt 3.0 (Debian 13+) refuses to parse, breaking every
     * later apt call: ours was only the bootstrap. */
    osr_apt_prune_bootstrap_lists();
    if (apt_get("update", NULL) != 0)
        osr_warn(
            "apt-get update failed after handing the Yandex repo to the vendor list");
    return 1;
}

/* VendorRepo -- one vendor's apt and dnf repositories, under one signing key:
 * apt_uri without its scheme, opts as apt_vendor_repo takes them, suite and
 * component in one string. */
typedef struct {
    const char *name;
    const char *key_url;
    const char *apt_uri;
    const char *apt_opts;
    const char *apt_suite;
    const char *dnf_url;
} VendorRepo;

/* vendor_install -- install package from the vendor's repository for this
 * package manager, adding it when no list has it yet. The install is a native
 * one, so a rerun upgrades it and a hold is kept. */
static int vendor_install(const VendorRepo *r, const char *package) {
    Str list, source;

    str_initv(&list, &source, (Str *)NULL);
    str_setz(&list, env_str("OSR_APT_DIR", "/etc/apt"), "/sources.list.d/",
             (const char *)NULL);
    if (strcmp(osr_mod_pkg(), "dnf") == 0) {
        dnf_vendor_repo(r->name, r->key_url, r->dnf_url);
    } else if (!osr_apt_repo_configured(r->apt_uri, str_text(&list))) {
        str_setz(&source, "https://", r->apt_uri, " ", r->apt_suite,
                 (const char *)NULL);
        apt_vendor_repo(r->name, r->key_url, r->apt_uri, r->apt_opts,
                        str_text(&source));
    }
    str_freev(&list, &source, (Str *)NULL);
    return osr_pkg_native_install(package);
}

/* provide_onlyoffice -- ONLYOFFICE Desktop Editors on Debian, Ubuntu and
 * Fedora, which no distro package replaces. */
static int provide_onlyoffice(void) {
    /* "squeeze" is the vendor's one suite, for every release. */
    static const VendorRepo repo = {
        "onlyoffice",
        "https://download.onlyoffice.com/GPG-KEY-ONLYOFFICE",
        "download.onlyoffice.com/repo/debian",
        "",
        "squeeze main",
        "https://download.onlyoffice.com/repo/centos/main/noarch/"
    };
    return vendor_install(&repo, "onlyoffice-desktopeditors");
}

/* provide_google_chrome -- Google Chrome on Debian, Ubuntu and Fedora, from
 * Google. The .deb's postinst writes a source list of its own for this
 * repository, with another signed-by: ours was only the bootstrap. */
static int provide_google_chrome(void) {
    static const VendorRepo repo = {
        "google-chrome",
        "https://dl.google.com/linux/linux_signing_key.pub",
        "dl.google.com/linux/chrome-stable/deb",
        "arch=amd64 ",
        "stable main",
        "https://dl.google.com/linux/chrome/rpm/stable/x86_64"
    };
    int ok = vendor_install(&repo, "google-chrome-stable");

    osr_apt_prune_bootstrap_lists();
    return ok;
}

/* provide_ladybird -- Ladybird on the Ubuntu releases the project has a suite
 * for, and on Fedora, from its own repositories. */
static int provide_ladybird(void) {
    VendorRepo repo = { "ladybird",
                        "https://apt.ladybird.org/ladybird.asc",
                        "apt.ladybird.org",
                        "",
                        NULL,
                        "https://rpm.ladybird.org/" };
    Str suite;
    int ok;

    if (strcmp(osr_mod_pkg(), "dnf") == 0)
        repo.key_url = "https://rpm.ladybird.org/RPM-GPG-KEY-ladybird";
    str_init(&suite);
    str_setz(&suite, env_str("OSR_CODENAME", ""), " main", (const char *)NULL);
    repo.apt_suite = str_text(&suite);
    ok = vendor_install(&repo, "ladybird");
    str_free(&suite);
    return ok;
}

/* provide_vscode_insiders -- VS Code's daily build on Debian, Ubuntu and
 * Fedora, from Microsoft. */
static int provide_vscode_insiders(void) {
    static const VendorRepo repo = {
        "vscode",
        "https://packages.microsoft.com/keys/microsoft.asc",
        "packages.microsoft.com/repos/code",
        "arch=amd64,arm64,armhf ",
        "stable main",
        "https://packages.microsoft.com/yumrepos/vscode"
    };
    return vendor_install(&repo, "code-insiders");
}

/* provide_waydroid -- Waydroid on Debian and Ubuntu, whose archives lack it.
 * The vendor has a suite per release, so an unknown one stops here rather
 * than leave apt a repository it cannot read. */
static int provide_waydroid(void) {
    VendorRepo repo = { "waydroid",
                        "https://repo.waydro.id/waydroid.gpg",
                        "repo.waydro.id",
                        "",
                        NULL,
                        NULL };
    const char *codename = env_str("OSR_CODENAME", "");
    Str url, body, suite;
    int ok;

    str_initv(&url, &body, &suite, (Str *)NULL);
    str_setz(&url, "https://repo.waydro.id/dists/", codename, "/InRelease",
             (const char *)NULL);
    if (*codename == '\0' || !osr_fetch_buffer(&body, str_text(&url)))
        osr_die("repo.waydro.id has no packages for '%s', or is unreachable",
                codename);
    str_setz(&suite, codename, " main", (const char *)NULL);
    repo.apt_suite = str_text(&suite);
    ok = vendor_install(&repo, "waydroid");
    str_freev(&url, &body, &suite, (Str *)NULL);
    return ok;
}

/* provide_gh_apt -- the GitHub CLI from GitHub's own apt repository, for the
 * apt releases that package no gh (Debian bullseye). apt then upgrades it. */
static int provide_gh_apt(void) {
    apt_vendor_repo(
        "githubcli",
        "https://cli.github.com/packages/githubcli-archive-keyring.gpg",
        "cli.github.com/packages", "",
        "https://cli.github.com/packages stable main");
    apt_install_from("gh");
    return 1;
}

/* provide_fastfetch_ppa -- fastfetch from its maintainer's Launchpad PPA
 * (ppa:zhangsongcui3371/fastfetch, named in the upstream README), for the
 * Ubuntu releases that package none. apt then upgrades it. */
static int provide_fastfetch_ppa(void) {
    static const char ppa[] =
        "https://ppa.launchpadcontent.net/zhangsongcui3371/fastfetch/ubuntu";
    Str source;

    str_init(&source);
    str_setz(&source, ppa, " ", env_str("OSR_CODENAME", ""), " main",
             (const char *)NULL);
    apt_vendor_repo(
        "fastfetch",
        "https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search="
        "0xEB65EE19D802F3EB1A13CFE47E2E5CB4D4865F21",
        "ppa.launchpadcontent.net/zhangsongcui3371/fastfetch", "",
        str_text(&source));
    apt_install_from("fastfetch");
    str_free(&source);
    return 1;
}

/* apt_pin -- write pin as the apt preferences file name. */
static void apt_pin(const char *name, const char *pin) {
    Str pref;

    str_init(&pref);
    str_setz(&pref, env_str("OSR_APT_DIR", "/etc/apt"), "/preferences.d",
             (const char *)NULL);
    (void)osr_mkdir_p_root(pref.p);
    str_addzz(&pref, "/", name, (const char *)NULL);
    if (!osr_write_root(pref.p, pin)) osr_warnf("failed to write %s", pref.p);
    str_free(&pref);
}

/* provide_firefox_mozilla -- Firefox from Mozilla's own apt repository, for
 * Ubuntu, whose `firefox` package only installs the snap. The pin puts the
 * repo above the Ubuntu archive, so apt never brings the snap stub back. */
static int provide_firefox_mozilla(void) {
    static const char pin[] = "Package: *\n"
                              "Pin: origin packages.mozilla.org\n"
                              "Pin-Priority: 1000\n";

    apt_vendor_repo("mozilla",
                    "https://packages.mozilla.org/apt/repo-signing-key.gpg",
                    "packages.mozilla.org/apt", "",
                    "https://packages.mozilla.org/apt mozilla main");
    apt_pin("mozilla", pin);
    apt_install_from("firefox");
    return 1;
}

/* provide_chromium_xtradeb -- Chromium for Ubuntu, whose own package only
 * installs the snap, from the xtradeb PPA (ppa:xtradeb/apps), a rebuild of
 * Debian's. The PPA carries many more apps: the pin, written before apt sees
 * the PPA, takes nothing else from it. */
static int provide_chromium_xtradeb(void) {
    static const char pin[] = "Package: *\n"
                              "Pin: release o=LP-PPA-xtradeb-apps\n"
                              "Pin-Priority: 1\n\n"
                              "Package: chromium chromium-*\n"
                              "Pin: release o=LP-PPA-xtradeb-apps\n"
                              "Pin-Priority: 500\n";
    VendorRepo repo = {
        "xtradeb",
        "https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search="
        "0x5301FA4FD93244FBC6F6149982BB6851C64F6880",
        "ppa.launchpadcontent.net/xtradeb/apps/ubuntu",
        "",
        NULL,
        NULL
    };
    Str suite;
    int ok;

    apt_pin("xtradeb", pin);
    str_init(&suite);
    str_setz(&suite, env_str("OSR_CODENAME", ""), " main", (const char *)NULL);
    repo.apt_suite = str_text(&suite);
    ok = vendor_install(&repo, "chromium");
    str_free(&suite);
    return ok;
}

/* provide_betterlockscreen -- the lock screen the i3 config calls for both
 * xss-lock and $mod+Escape, on the distros that do not package it
 * (Debian/Ubuntu). Upstream is a shell script, so the install is a copy from
 * the release tarball, plus its systemd unit where systemd runs. */
static int provide_betterlockscreen(void) {
    /* Over 40 lines: fetch, unpack, install the script, then the unit. */
    /* The runtime closure; feh is in the rice too, but a --module run is not
     * a full rice run. */
    static const char *const deps[] = { "i3lock-color", "imagemagick",
                                        "xorg-xrandr", "feh", NULL };
    Str tag, tmp, tar_path, url, src, unit;
    char *argv[6];

    bld_pkg(deps);
    str_init(&tag);
    if (!bld_release_check(&tag, "betterlockscreen/betterlockscreen",
                           "betterlockscreen", "betterlockscreen")) {
        str_free(&tag);
        return 1;
    }

    str_initv(&tmp, &tar_path, &url, &src, &unit, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/bls.tar.gz", (const char *)NULL);
    str_addz(
        &url,
        "https://github.com/betterlockscreen/betterlockscreen/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to download betterlockscreen %s", str_text(&tag));
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract the betterlockscreen tarball");
    }
    if (!bld_find_file_depth(&src, str_text(&tmp), "betterlockscreen", 2)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("no betterlockscreen script in %s", str_text(&tag));
    }
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = src.p;
    argv[4] = (char *)"/usr/local/bin/betterlockscreen";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to install betterlockscreen");
    }

    /* The unit that locks on suspend; on runit or OpenRC the i3 config's
     * `xss-lock --transfer-sleep-lock` carries the inhibitor instead. */
    if (bld_find_file(&unit, str_text(&tmp), "betterlockscreen@.service")
        && strcmp(osr_mod_init(), "systemd") == 0
        && dir_exists("/usr/lib/systemd/system")) {
        argv[0] = (char *)"install";
        argv[1] = (char *)"-m";
        argv[2] = (char *)"0644";
        argv[3] = unit.p;
        argv[4] = (char *)"/usr/lib/systemd/system/betterlockscreen@.service";
        argv[5] = NULL;
        (void)osr_run_root(argv);
    }
    bld_rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &url, &src, &unit, (Str *)NULL);
    if (!osr_have_cmd("betterlockscreen"))
        osr_die("betterlockscreen installed but is not on PATH");
    return 1;
}

/* provide_tcc -- TinyCC from the upstream mob branch into /usr/local, for
 * the targets that package it nowhere (Fedora, Alpine before 3.22). The
 * branch, not a tag: the last release (0.9.27, 2017) does not build against
 * a current glibc, and every distro that ships tcc ships a `mob` snapshot.
 * Nothing else links libtcc, so no ldconfig run. */
static int provide_tcc(void) {
    /* Over 40 lines: fetch, configure, make and install, each failing alone. */
    static const char *const deps[] = { "build", "tcc-build-deps", NULL };
    Str tmp, tar_path, src, jobs;
    char *argv[6];

    if (osr_have_cmd("tcc")) {
        osr_info_installed("tcc", NULL);
        return 1;
    }
    bld_pkg(deps);

    str_initv(&tmp, &tar_path, &src, &jobs, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/tcc.tar.gz", (const char *)NULL);
    if (!osr_fetch_download(
            "https://github.com/TinyCC/tinycc/archive/refs/heads/mob.tar.gz",
            tar_path.p, 0)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to download the tinycc sources");
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract the tinycc tarball");
    }
    str_addzz(&src, str_text(&tmp), "/tinycc-mob", (const char *)NULL);

    /* The bounds checker (`tcc -b`, debug only) reaches for glibc's
     * __ctype_b_loc and does not compile on musl: dropped everywhere. */
    bld_jobs_flag(&jobs);
    argv[0] = (char *)"./configure";
    argv[1] = (char *)"--prefix=/usr/local";
    argv[2] = (char *)"--config-bcheck=no";
    argv[3] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("tcc configure failed");
    }
    argv[0] = (char *)"make";
    argv[1] = jobs.p;
    argv[2] = NULL;
    if (bld_run_in_dir(str_text(&src), AS_SELF, argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("tcc build failed");
    }
    argv[0] = (char *)"make";
    argv[1] = (char *)"-C";
    argv[2] = src.p;
    argv[3] = (char *)"install";
    argv[4] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("tcc install failed");
    }
    bld_rm_rf(str_text(&tmp));

    str_freev(&tmp, &tar_path, &src, &jobs, (Str *)NULL);
    if (!osr_have_cmd("tcc")) osr_die("tcc installed but is not on PATH");
    return 1;
}

/* provide_autotiling -- dwindle-style splits for i3, where it is PyPI-only
 * and PEP 668 forbids a system `pip install`: the release's main.py goes to
 * /usr/local/bin and imports the packaged python3-i3ipc. */
static int provide_autotiling(void) {
    /* Over 40 lines: fetch, unpack, find and install, each failing alone. */
    static const char *const deps[] = { "python3-i3ipc", NULL };
    Str tag, tmp, tar_path, url, src;
    char *argv[6];

    bld_pkg(deps);
    str_init(&tag);
    bld_tag_of(&tag, "nwg-piotr/autotiling"); /* v1.9.4 */
    osr_infof("installing autotiling %s", bld_tag_bare(&tag));

    str_initv(&tmp, &tar_path, &url, &src, (Str *)NULL);
    if (!bld_make_tmp_dir(&tmp))
        osr_die("failed to create a temporary directory");
    str_addzz(&tar_path, str_text(&tmp), "/at.tar.gz", (const char *)NULL);
    str_addz(&url,
             "https://github.com/nwg-piotr/autotiling/archive/refs/tags/");
    str_addzz(&url, str_text(&tag), ".tar.gz", (const char *)NULL);
    if (!osr_fetch_download(str_text(&url), tar_path.p, 0)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to download autotiling %s", str_text(&tag));
    }
    if (!bld_unpack(tar_path.p, tmp.p)) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to extract the autotiling tarball");
    }
    if (!bld_find_path(&src, str_text(&tmp), "/autotiling/main.py")) {
        bld_rm_rf(str_text(&tmp));
        osr_die("no autotiling/main.py in %s", str_text(&tag));
    }
    /* main.py has its own shebang and __main__ guard: no console_script
     * wrapper is needed. */
    argv[0] = (char *)"install";
    argv[1] = (char *)"-m";
    argv[2] = (char *)"0755";
    argv[3] = src.p;
    argv[4] = (char *)"/usr/local/bin/autotiling";
    argv[5] = NULL;
    if (osr_run_root(argv) != 0) {
        bld_rm_rf(str_text(&tmp));
        osr_die("failed to install autotiling");
    }
    bld_rm_rf(str_text(&tmp));

    str_freev(&tag, &tmp, &tar_path, &url, &src, (Str *)NULL);
    if (!osr_have_cmd("autotiling"))
        osr_die("autotiling installed but is not on PATH");
    return 1;
}

/* --- LLVM (apt.llvm.org, else the upstream release) ----------------------
 * Many releases ship an LLVM older than OSR_LLVM_MAJOR. apt.llvm.org comes
 * first, so apt keeps it current; else LLVM's own release tarball, a glibc
 * build for x86_64 and aarch64, in osr_llvm_prefix(). Either way the plain
 * names are linked into /usr/local/bin, which precedes the distro's /usr/bin.
 */
#define LLVM_REPO     "llvm/llvm-project"
#define LLVM_TAG_STEM "llvmorg-"

/* The tools put on PATH; apt.llvm.org ships each as /usr/bin/<tool>-<N>. */
static const char *const llvm_tools[] = {
    "clang", "clang++", "clang-format", "clang-tidy", "clangd", "ld.lld", NULL
};
/* The apt.llvm.org packages (each <name>-<N>) that carry llvm_tools. */
static const char *const llvm_debs[] = { "clang",  "clang-format", "clang-tidy",
                                         "clangd", "lld",          NULL };

const char *osr_llvm_prefix(void) {
    return env_str("OSR_LLVM_PREFIX", "/opt/llvm-" OSR_LLVM_MAJOR);
}

int osr_llvm_release_installed(void) {
    char stamp[OSR_PATH_MAX];
    return osr_path_join(stamp, sizeof(stamp), osr_llvm_prefix(),
                         ".osr-version")
           && file_exists(stamp);
}

/* llvm_apt_repo -- add apt.llvm.org's llvm-toolchain-<codename>-<N>; 0 when
 * this is no apt system, or apt.llvm.org carries no such suite for this
 * release or cannot be reached. */
static int llvm_apt_repo(void) {
    const char *codename = env_str("OSR_CODENAME", "");
    Str base, suite, probe, source;
    int ok;

    if (strcmp(osr_mod_pkg(), "apt") != 0 || *codename == '\0') return 0;
    str_initv(&base, &suite, &probe, &source, (Str *)NULL);
    str_setz(&base, "https://apt.llvm.org/", codename, "/", (const char *)NULL);
    str_setz(&suite, "llvm-toolchain-", codename, "-", OSR_LLVM_MAJOR,
             (const char *)NULL);
    str_setz(&probe, base.p, "dists/", suite.p, "/Release", (const char *)NULL);
    ok = osr_fetch_buffer(&source, probe.p);
    if (ok) {
        str_setz(&source, base.p, " ", suite.p, " main", (const char *)NULL);
        str_setz(&probe, "apt.llvm.org/", codename, (const char *)NULL);
        apt_vendor_repo("apt.llvm.org",
                        "https://apt.llvm.org/llvm-snapshot.gpg.key", probe.p,
                        "", str_text(&source));
    }
    str_freev(&base, &suite, &probe, &source, (Str *)NULL);
    return ok;
}

/* llvm_apt_install -- debs from apt.llvm.org, each as <name>-<N>. Dies on a
 * failed install. */
static void llvm_apt_install(const char *const debs[]) {
    Str name;
    size_t i;

    str_init(&name);
    for (i = 0; debs[i] != NULL; i++) {
        str_setz(&name, debs[i], "-", OSR_LLVM_MAJOR, (const char *)NULL);
        apt_install_from(name.p);
    }
    str_free(&name);
}

/* llvm_link -- each of tools, found as <dir>/<tool><suffix>, linked onto PATH
 * under its plain name. */
static void llvm_link(const char *dir, const char *suffix,
                      const char *const tools[]) {
    Str exe;
    size_t i;

    str_init(&exe);
    for (i = 0; tools[i] != NULL; i++) {
        str_setz(&exe, dir, "/", tools[i], suffix, (const char *)NULL);
        bld_link_bin(exe.p, tools[i]);
    }
    str_free(&exe);
}

/* provide_clang_format -- clang-format OSR_LLVM_MAJOR from apt.llvm.org, for
 * an apt release whose clang-format is older. Only warns when apt.llvm.org
 * carries no suite for this release, or cannot be reached: the older
 * clang-format still works. */
static int provide_clang_format(void) {
    static const char *const one[] = { "clang-format", NULL };

    if (!llvm_apt_repo()) {
        osr_warnf("found no llvm-toolchain-%s-%s on apt.llvm.org - "
                  "clang-format %s is not available for this release",
                  env_str("OSR_CODENAME", ""), OSR_LLVM_MAJOR, OSR_LLVM_MAJOR);
        return 1;
    }
    osr_infof("installing clang-format %s from apt.llvm.org", OSR_LLVM_MAJOR);
    llvm_apt_install(one);
    llvm_link("/usr/bin", "-" OSR_LLVM_MAJOR, one);
    return 1;
}

/* llvm_release -- LLVM's newest OSR_LLVM_MAJOR.x release into the prefix,
 * stamped with its version so a rerun upgrades within the major. The tree is
 * root's: a compiler a root build runs must not be writable by the user. */
static void llvm_release(const char *prefix) {
    static const char *const arches[] = { "x86_64", "X64", "aarch64", "ARM64",
                                          NULL };
    Str tag, url, stamp, have, file;
    const char *ver;

    if (!bld_has_glibc())
        osr_die("LLVM publishes glibc builds only, and this release ships no "
                "LLVM %s",
                OSR_LLVM_MAJOR);
    str_initv(&tag, &url, &stamp, &have, &file, (Str *)NULL);
    str_setz(&stamp, prefix, "/.osr-version", (const char *)NULL);
    str_setz(&file, prefix, "/bin/clang", (const char *)NULL);
    if (access(str_text(&file), X_OK) == 0) bld_read_stamp(&have, stamp.p);
    if (!bld_newest_tag(&tag, LLVM_REPO, LLVM_TAG_STEM OSR_LLVM_MAJOR ".")) {
        if (have.len == 0)
            osr_die("failed to resolve the latest LLVM %s release",
                    OSR_LLVM_MAJOR);
        osr_warnf("could not look up the latest LLVM %s release - keeping %s",
                  OSR_LLVM_MAJOR, str_text(&have));
        str_setz(&tag, LLVM_TAG_STEM, str_text(&have), (const char *)NULL);
    }
    ver = str_text(&tag) + strlen(LLVM_TAG_STEM);

    if (bld_version_plan("LLVM", str_text(&have), ver)) {
        str_setz(&file, "LLVM-", ver, "-Linux-", bld_arch_map(arches, "LLVM"),
                 ".tar.zst", (const char *)NULL);
        bld_gh_asset(&url, LLVM_REPO, &tag, str_text(&file));
        bld_opt_install_tree(prefix, str_text(&url), 0, "bin/clang", "llvm");
        str_setz(&have, ver, "\n", (const char *)NULL);
        (void)osr_write_root(stamp.p, str_text(&have));
        (void)osr_chown_r("root:root", prefix);
    }
    str_freev(&tag, &url, &stamp, &have, &file, (Str *)NULL);
}

/* llvm_provide -- what (for the log) at OSR_LLVM_MAJOR: debs from apt.llvm.org
 * where it carries this release, else LLVM's own release; then tools linked
 * onto PATH. */
static int llvm_provide(const char *what, const char *const debs[],
                        const char *const tools[]) {
    char bin[OSR_PATH_MAX];

    if (llvm_apt_repo()) {
        osr_infof("installing %s %s from apt.llvm.org", what, OSR_LLVM_MAJOR);
        llvm_apt_install(debs);
        llvm_link("/usr/bin", "-" OSR_LLVM_MAJOR, tools);
        return 1;
    }
    llvm_release(osr_llvm_prefix());
    if (!osr_path_join(bin, sizeof(bin), osr_llvm_prefix(), "bin"))
        osr_die("the LLVM prefix is too long: %s", osr_llvm_prefix());
    llvm_link(bin, "", tools);
    return 1;
}

/* provide_llvm -- clang, clang-format and their tools at OSR_LLVM_MAJOR. */
static int provide_llvm(void) {
    return llvm_provide("LLVM", llvm_debs, llvm_tools);
}

/* provide_clang_format_23 -- clang-format alone at OSR_LLVM_MAJOR: from
 * apt.llvm.org it is one package; LLVM's own release ships the whole tree. */
static int provide_clang_format_23(void) {
    static const char *const one[] = { "clang-format", NULL };
    return llvm_provide("clang-format", one, one);
}

/* --- the registry ---------------------------------------------------- */

const Builder bld_vendor[] = {
    { "provide_gh_apt", provide_gh_apt, 0, 0 },
    { "provide_fastfetch_ppa", provide_fastfetch_ppa, 0, 0 },
    { "provide_firefox_mozilla", provide_firefox_mozilla, 0, 0 },
    { "provide_yandex_browser", provide_yandex_browser, 0, 0 },
    { "provide_onlyoffice", provide_onlyoffice, 1, 0 },
    { "provide_google_chrome", provide_google_chrome, 1, 0 },
    { "provide_ladybird", provide_ladybird, 1, 0 },
    { "provide_chromium_xtradeb", provide_chromium_xtradeb, 1, 0 },
    { "provide_vscode_insiders", provide_vscode_insiders, 1, 0 },
    { "provide_waydroid", provide_waydroid, 1, 0 },
    { "provide_proteus", provide_proteus, 0, 0 },
    { "provide_betterlockscreen", provide_betterlockscreen, 1, 0 },
    { "provide_autotiling", provide_autotiling, 0, 0 },
    { "provide_tcc", provide_tcc, 0, 0 },
    { "provide_clang_format", provide_clang_format, 0, 0 },
    { "provide_llvm", provide_llvm, 1, 0 },
    { "provide_clang_format_23", provide_clang_format_23, 1, 0 },
    { NULL, NULL, 0, 0 }
};
