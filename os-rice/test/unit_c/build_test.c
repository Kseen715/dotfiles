/* test/unit_c/build_test.c -- the `source:` builders: everything os-rice
 * installs that no package manager on the box carries.
 *
 * A builder is the least safe thing in the tree. It reaches the network, it
 * unpacks an archive, and it runs `install` and `make install` as root -- so
 * the ASSET NAME is the whole game. Every project spells its release assets
 * differently and changes that spelling between versions:
 *
 *   btop     btop-x86_64-unknown-linux-musl.tar.gz   (uname arch)
 *   lsd      lsd-v1.2.3-x86_64-...tar.gz             (tag repeated, `v`
 *                                                    and all)
 *   fzf      fzf-1.2.3-linux_amd64.tar.gz            (no `v`, underscore arch)
 *
 * Get one wrong and the download 404s, which `curl -f` turns into a failure --
 * so the failure is at least loud. Get the ARCH wrong and it silently installs
 * the binary for another machine. Both are asserted, per builder, by name.
 *
 * IDEMPOTENCY IS A VERSION, NOT PRESENCE. A release builder compares what is
 * installed with the newest release: equal skips, older upgrades. fzf and
 * chafa also have a floor the modules check before calling them -- fzf below
 * 0.66 has no --gutter and its up-arrow widget dies the moment it is pressed,
 * and chafa below 1.16 has no --probe and yazi's image preview does nothing.
 *
 * A VENDOR APT REPO is added with its key scoped by signed-by=, and then the
 * package is an ordinary apt package that system upgrades keep current.
 *
 * Hermetic: curl serves canned release JSON and writes a payload where the
 * fetch asked for one; tar and unzip PLANT the binaries the builder is about
 * to look for, inside the sandbox only -- a builder that unpacks into a real
 * prefix (zig into /usr/local/zig-<v>) must not have that prefix created here.
 * Everything that mutates the system logs and does nothing.
 */
#include "../harness.c"

static OsrSandbox sb;

/* plant -- which binaries the archive stubs lay down when they "unpack". A
 * builder then finds them with its own search and installs them. */
static void plant(const char *names) { osr_sb_env(&sb, "PLANT", names); }

/* plant_paths -- for the builders that unpack a SOURCE tree and run something
 * out of it: each entry is a path relative to the -C dir, optionally
 * `path=content`. Without content it is written executable, because that is
 * what ./configure and ./get-deps have to be. */
static void plant_paths(const char *paths) {
    osr_sb_env(&sb, "PLANTPATHS", paths);
}

/* build -- `osr build run <fn>`, from a clean scratch directory. */
static int build(const char *fn) {
    osr_sb_rm(&sb, "scratch");
    osr_sb_mkdir(&sb, "scratch");
    osr_sb_reset(&sb);
    return osr_sb_run_core(&sb, "build", "run", fn, (const char *)NULL);
}

static void ran(const char *needle, const char *label) {
    osr_assert_log(&sb, needle, label);
}
static void did_not(const char *needle, const char *label) {
    osr_refute_log(&sb, needle, label);
}
static void said(const char *needle, const char *label) {
    osr_assert_true(strstr(osr_sb_capture_both(&sb), needle) != NULL, label);
}

int main(void) {
    HStr p;

    osr_sb_init(&sb);
    hs_init(&p);

    osr_sb_env_ubuntu(&sb);
    /* Pinned so the `-j` a builder passes is the scenario's rather than the
     * build machine's core count. */
    osr_sb_env(&sb, "OSR_BUILD_JOBS", "4");
    hs_path(&p, hs_text(&sb.root), "scratch");
    osr_sb_env(&sb, "TMPDIR", hs_text(&p));
    osr_sb_env(&sb, "TMPROOT", hs_text(&sb.root));
    /* The archive stubs need a real mkdir to plant with, and their own name is
     * a logging stub by then. */
    osr_sb_env(&sb, "REALMKDIR", "/bin/mkdir");
    plant("");
    plant_paths("");

    /* Every mktemp path carries a random suffix; it is not a decision a
     * builder made about the box. */
    osr_sb_mask(&sb, "tmp.");

    /* --- curl: canned release metadata, and a payload where asked ------- */
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _url=; _prev=\n"
            "for _a in \"$@\"; do\n"
            "  [ \"$_prev\" = \"-o\" ] && _dest=$_a\n"
            "  case \"$_a\" in https://*) _url=$_a ;; esac\n"
            "  _prev=$_a\n"
            "done\n"
            "[ -n \"$OFFLINE\" ] && [ -z \"$_dest\" ] && exit 22\n"
            "case \"$_url\" in\n"
            "  *apt.llvm.org/stonking/*) exit 22 ;;\n"
            "  *api.github.com*/releases/latest)\n"
            "    _json=\"{\\\"tag_name\\\": \\\"${TAG:-v1.2.3}\\\"}\" ;;\n",
            /* Newest first, as GitHub lists them, with a branch tag and a
             * release candidate on top that an LLVM 23 lookup must skip. */
            "  *llvm-project/tags*) _json='[{\"name\": \"llvmorg-24-init\"}, "
            "{\"name\": \"llvmorg-23.1.9-rc1\"}, "
            "{\"name\": \"llvmorg-23.1.8\"}, "
            "{\"name\": \"llvmorg-23.1.7\"}]' ;;\n"
            "  *api.github.com*) _json='[{\"name\": \"v1.2.3\"}]' ;;\n"
            /* Both asset namings upstream has used -- zig-<arch>-linux on
             * 0.15+, zig-linux-<arch> on 0.14 and older -- newest first, which
             * is the order the "no version pinned" path relies on. */
            "  *ziglang.org*index.json) _json='{\n"
            "  \"0.15.1\": {\n",
            "    \"x86_64-linux\": { \"tarball\": \"https://ziglang.org/download/0.15.1/zig-x86_64-linux-0.15.1.tar.xz\" },\n"
            "    \"aarch64-linux\": { \"tarball\": \"https://ziglang.org/download/0.15.1/zig-aarch64-linux-0.15.1.tar.xz\" }\n"
            "  },\n"
            "  \"0.14.1\": {\n"
            "    \"x86_64-linux\": { \"tarball\": \"https://ziglang.org/download/0.14.1/zig-linux-x86_64-0.14.1.tar.xz\" }\n"
            "  }\n"
            "}' ;;\n"
            "  *packages.mozilla.org*) _armored=1 ;;\n"
            "  *ghostty-ubuntu*) _json=true ;;\n"
            "  *latest-linux.yml) _json='version: 1.342.0-45837' ;;\n",
            "  *) _json= ;;\n"
            "esac\n"
            "if [ -n \"$_dest\" ] && [ -n \"${_armored:-}\" ]; then\n"
            "  printf -- '-----BEGIN PGP PUBLIC KEY BLOCK-----\\n' >\"$_dest\"\n"
            "elif [ -n \"$_dest\" ]; then printf 'payload\\n' >\"$_dest\"\n",
            "elif [ -n \"$_json\" ]; then printf '%s\\n' \"$_json\"\n"
            "fi\n"
            "exit 0\n",
            (const char *)NULL));

    /* --- tar / unzip: log, then plant what the builder will look for ---- */
    osr_sb_stub_body(
        &sb, "tar",
        osr_sb_cat(
            &sb,
            "printf 'tar %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dir=; _prev=\n"
            "for _a in \"$@\"; do [ \"$_prev\" = \"-C\" ] && _dir=$_a; _prev=$_a; done\n"
            "[ -n \"$_dir\" ] || exit 0\n"
            /* Only ever inside the sandbox: a builder unpacking into a real
         * prefix must not have that prefix created by a test. */
            "case \"$_dir\" in \"$TMPROOT\"*) ;; *) exit 0 ;; esac\n"
            "\"$REALMKDIR\" -p \"$_dir/inner\"\n"
            "for _b in $PLANT; do\n"
            "  printf '#!/bin/sh\\n' >\"$_dir/inner/$_b\"; chmod +x \"$_dir/inner/$_b\"\n"
            "done\n"
            "for _p in $PLANTPATHS; do\n"
            "  case \"$_p\" in *=*) _rel=${_p%%=*}; _txt=${_p#*=} ;; *) _rel=$_p; _txt= ;; esac\n",
            /* Only make a parent when there IS one: stripping `/<tail>` off a
         * slash-less path yields the path itself, which would create a
         * DIRECTORY where the file is supposed to go. */
            "  case \"$_rel\" in */*) \"$REALMKDIR\" -p \"$_dir/${_rel%/*}\" ;; esac\n"
            "  if [ -n \"$_txt\" ]; then printf '%s\\n' \"$_txt\" >\"$_dir/$_rel\"\n"
            "  else\n"
            "    printf '#!/bin/sh\\nprintf \"%%s %%s%%s\\\\n\" \"$0\" \"$*\" "
            "\"${PKG_CONFIG_PATH:+ PKG_CONFIG_PATH=$PKG_CONFIG_PATH}\" >>\"$LOG\"\\n' "
            ">\"$_dir/$_rel\"\n"
            "    chmod +x \"$_dir/$_rel\"\n"
            "  fi\n"
            "done\n"
            "exit 0\n",
            (const char *)NULL));
    osr_sb_stub_body(
        &sb, "unzip",
        "printf 'unzip %s\\n' \"$*\" >>\"$LOG\"\n"
        "_dir=; _prev=\n"
        "for _a in \"$@\"; do [ \"$_prev\" = \"-d\" ] && _dir=$_a; _prev=$_a; done\n"
        "[ -n \"$_dir\" ] || exit 0\n"
        "case \"$_dir\" in \"$TMPROOT\"*) ;; *) exit 0 ;; esac\n"
        "\"$REALMKDIR\" -p \"$_dir/inner\"\n"
        "for _b in $PLANT; do\n"
        "  printf '#!/bin/sh\\n' >\"$_dir/inner/$_b\"; chmod +x \"$_dir/inner/$_b\"\n"
        "done\n"
        "exit 0\n");

    osr_sb_stub_body(
        &sb, "git",
        "printf 'git %s\\n' \"$*\" >>\"$LOG\"\n"
        "[ \"$1\" = clone ] || exit 0\n"
        "for _a in \"$@\"; do _dst=$_a; done\n"
        "case \"$_dst\" in \"$TMPROOT\"*) ;; *) exit 0 ;; esac\n"
        "\"$REALMKDIR\" -p \"$_dst/assets/icon\" \"$_dst/target/release\"\n"
        /* ./get-deps is upstream's own dependency installer, run out of the
         * checkout, so it has to be a real executable to be reachable. */
        "printf '#!/bin/sh\\nprintf \"get-deps %%s\\\\n\" \"$*\" >>\"$LOG\"\\n' "
        ">\"$_dst/get-deps\"\n"
        "chmod +x \"$_dst/get-deps\"\n"
        ": >\"$_dst/assets/wezterm.desktop\"\n"
        ": >\"$_dst/assets/icon/terminal.png\"\n"
        ": >\"$_dst/PKGBUILD\"\n"
        "exit 0\n");

    /* Everything that mutates the machine: logs, does nothing. */
    {
        static const char *const quiet[] = { "install", "apt-get", "make",
                                             "makepkg", "pacman",  "ldconfig",
                                             "zig",     "mkdir",   "ln",
                                             "dnf",     "bash",    "apt-mark",
                                             NULL };
        int i;
        for (i = 0; quiet[i] != NULL; i++) {
            HStr body;
            hs_init(&body);
            hs_add(&body, "printf '");
            hs_add(&body, quiet[i]);
            hs_add(&body, " %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
            osr_sb_stub_body(&sb, quiet[i], hs_text(&body));
            hs_free(&body);
        }
    }
    osr_sb_stub_body(&sb, "dpkg", "exit 1\n");
    osr_sb_stub_body(&sb, "rpm", "exit 1\n");
    /* cmake reports the parallelism it was given through the environment, so
     * the -j a builder chose is visible in the log. */
    osr_sb_stub_body(
        &sb, "cmake",
        "printf 'cmake %s%s\\n' \"$*\" "
        "\"${CMAKE_BUILD_PARALLEL_LEVEL:+ jobs=$CMAKE_BUILD_PARALLEL_LEVEL}\" >>\"$LOG\"\n"
        "exit 0\n");

    /* ================================================================
     * 1. The tarball builders -- one asset naming each
     * ================================================================ */
    plant("btop");
    build("provide_btop_tarball");
    ran("btop-x86_64-unknown-linux-musl.tar.gz",
        "btop: the asset arch is uname-style, not dpkg-style");
    said("installing btop 1.2.3",
         "btop: and the version being installed is named");
    ran("install -m 0755",
        "btop: the binary is installed 0755 -- an executable nobody can "
        "execute is the same as one that is not there");
    ran("/usr/local/bin/btop",
        "btop: into /usr/local/bin, which is ours and not the package "
        "manager's");
    ran("sudo install", "btop: and it escalates to put it there");

    /* A rerun is the update path: the installed version decides. */
    osr_sb_stub_body(&sb, "btop", "printf 'btop version: 1.0.0\\n'\n");
    plant("btop");
    build("provide_btop_tarball");
    said("upgrading btop 1.0.0 -> 1.2.3",
         "btop: an older install is upgraded, naming both versions");
    ran("btop-x86_64-unknown-linux-musl.tar.gz", "btop: from the new release");

    osr_sb_stub_body(&sb, "btop", "printf 'btop version: 1.2.3\\n'\n");
    build("provide_btop_tarball");
    did_not("btop-x86_64",
            "btop: the newest release already installed downloads nothing");
    said("btop 1.2.3 already installed", "btop: and says so");

    osr_sb_stub_body(&sb, "btop", "printf 'btop version: 1.10.0\\n'\n");
    build("provide_btop_tarball");
    did_not("btop-x86_64", "btop: a build newer than the release is never "
                           "downgraded");
    said("btop 1.10.0 is newer than the release 1.2.3 - keeping it",
         "btop: and says so");

    osr_sb_env(&sb, "OFFLINE", "1");
    osr_sb_stub_body(&sb, "btop", "printf 'btop version: 1.0.0\\n'\n");
    osr_assert_true(build("provide_btop_tarball") == 0,
                    "btop: with the release lookup down, an installed btop is "
                    "kept rather than failing the run");
    said("keeping btop 1.0.0", "btop: and the warning names what was kept");
    osr_sb_rm(&sb, "bin/btop");
    osr_assert_true(build("provide_btop_tarball") != 0,
                    "btop: with nothing installed and no release resolved, the "
                    "builder stops");
    osr_sb_env(&sb, "OFFLINE", "");

    plant("lsd");
    build("provide_lsd_tarball");
    ran("lsd-v1.2.3-x86_64-unknown-linux-gnu.tar.gz",
        "lsd: the asset repeats the tag, `v` and all");

    plant("fastfetch");
    build("provide_fastfetch_tarball");
    ran("fastfetch-linux-amd64.tar.gz",
        "fastfetch: x86_64 asks for the amd64 asset");

    /* ================================================================
     * 2. Arch handling
     * ================================================================ */
    osr_sb_env(&sb, "OSR_ARCH", "aarch64");
    plant("btop");
    build("provide_btop_tarball");
    ran("btop-aarch64-unknown-linux-musl.tar.gz",
        "btop: aarch64 resolves to its own asset");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    plant("btop");
    build("provide_btop_tarball");
    did_not(
        "install -m 0755",
        "btop: an architecture upstream ships no asset for installs NOTHING -- "
        "the alternative is putting an x86_64 binary on a riscv box");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");

    /* ================================================================
     * 3. fzf -- idempotency by VERSION
     * ================================================================ */
    plant("fzf");
    build("provide_fzf");
    ran("fzf-1.2.3-linux_amd64.tar.gz",
        "fzf: with no fzf on the box the release binary is fetched");

    osr_sb_stub_body(&sb, "fzf", "printf '0.30.0 (abc)\\n'\n");
    plant("fzf");
    build("provide_fzf");
    ran("fzf-1.2.3-linux_amd64.tar.gz",
        "fzf: an fzf OLDER than the minimum is replaced even though it is "
        "present -- below 0.66 there is no --gutter, and the up-arrow history "
        "widget dies the moment it is pressed");

    said("upgrading fzf 0.30.0 -> 1.2.3",
         "fzf: and the replacement names both versions");

    osr_sb_stub_body(&sb, "fzf", "printf '1.2.3 (abc)\\n'\n");
    build("provide_fzf");
    did_not("fzf-1.2.3-linux",
            "fzf: an fzf at the newest release is left alone");
    said("already", "fzf: and the version comparison is reported");
    osr_sb_rm(&sb, "bin/fzf");

    /* ================================================================
     * 4. The .deb builders
     * ================================================================ */
    plant("lsd");
    build("provide_lsd_deb");
    ran("lsd_1.2.3_amd64.deb", "lsd: the .deb carries the dpkg arch");
    ran("apt-get install -y",
        "lsd: and apt installs it, so the package database knows about it -- "
        "dpkg -i would leave dependencies unresolved");
    ran("DEBIAN_FRONTEND=noninteractive",
        "lsd: noninteractively, because nothing is watching");

    plant("fastfetch");
    build("provide_fastfetch_deb");
    ran("fastfetch-linux-amd64.deb", "fastfetch: the .deb asset naming");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    osr_sb_env(&sb, "OSR_ARCH_DEB", "riscv64");
    plant("fastfetch");
    build("provide_fastfetch_deb");
    ran("fastfetch-linux-riscv64.deb",
        "fastfetch: an arch with no special-case falls back to the dpkg name "
        "rather than giving up -- upstream may well ship it");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");
    osr_sb_env(&sb, "OSR_ARCH_DEB", "amd64");

    /* ================================================================
     * 4a. The desktop apps: the native package of whichever manager runs
     * ================================================================ */
    osr_sb_rm(&sb, "bin/photocraft-cli");
    build("provide_photocraft");
    ran("storytold/photocraft/releases/download/v1.2.3/"
        "photocraft-1.2.3-linux-x86_64.deb",
        "photocraft: apt gets the release's .deb");
    ran("apt-get install -y", "photocraft: through apt, which pulls its deps");
    said("installing PhotoCraft 1.2.3", "photocraft: and the version is named");

    osr_sb_env(&sb, "OSR_PKG", "dnf");
    build("provide_photocraft");
    ran("photocraft-1.2.3-linux-x86_64.rpm", "photocraft: dnf gets the .rpm");
    ran("dnf install -y", "photocraft: through dnf");

    osr_sb_env(&sb, "OSR_PKG", "pacman");
    build("provide_photocraft");
    ran("pacman -U --noconfirm", "photocraft: pacman gets the Arch package");
    ran("photocraft-1.2.3-linux-x86_64.pkg.tar.zst",
        "photocraft: under the vendor's own asset name");

    osr_sb_env(&sb, "OSR_PKG", "xbps");
    osr_sb_stub_body(&sb, "xbps-query", "exit 1\n");
    osr_sb_stub_body(&sb, "xbps-install",
                     "printf 'xbps-install %s\\n' \"$*\" >>\"$LOG\"\n");
    osr_sb_stub_body(&sb, "cp", "printf 'cp %s\\n' \"$*\" >>\"$LOG\"\n");
    build("provide_photocraft");
    ran("photocraft-1.2.3-linux-x86_64.tar.gz",
        "photocraft: a manager upstream has no package for gets the tarball");
    ran("cp -Rf ROOT/scratch/tmp.X ROOT/scratch/tmp.X /usr/local/",
        "photocraft: its bin/ and share/ laid over /usr/local");
    osr_sb_rm(&sb, "bin/cp");
    osr_sb_rm(&sb, "bin/xbps-query");
    osr_sb_rm(&sb, "bin/xbps-install");
    osr_sb_env(&sb, "OSR_PKG", "apt");

    osr_sb_stub_body(&sb, "photocraft-cli",
                     "printf 'photocraft-cli 1.2.3 (abc, 2026-01-02)\\n'\n");
    build("provide_photocraft");
    did_not("photocraft-1.2.3-linux",
            "photocraft: the newest release already installed is left alone");
    osr_sb_stub_body(&sb, "photocraft-cli",
                     "printf 'photocraft-cli 1.1.0\\n'\n");
    build("provide_photocraft");
    said("upgrading PhotoCraft 1.1.0 -> 1.2.3",
         "photocraft: and an older one is upgraded, naming both versions");
    osr_sb_rm(&sb, "bin/photocraft-cli");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    osr_assert_true(build("provide_photocraft") != 0,
                    "photocraft: an arch without a build stops the builder");
    did_not("linux-riscv64", "photocraft: before it asks for the asset");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");

    /* ================================================================
     * 4b. Vendor apt repositories
     *
     * The vendor's repo turns the app into an apt package, so the system's
     * own upgrades keep it current. Its key is scoped to that repo alone.
     * ================================================================ */
    osr_sb_mkdir(&sb, "etc/apt/sources.list.d");
    osr_sb_env(&sb, "OSR_APT_DIR", osr_sb_at(&sb, "etc/apt"));
    {
        char *list;

        build("provide_gh_apt");
        ran("https://cli.github.com/packages/githubcli-archive-keyring.gpg",
            "gh: GitHub's own signing key is fetched");
        ran("ROOT/etc/apt/keyrings/githubcli.gpg",
            "gh: into a keyring file of its own, named for a binary key");
        list = osr_sb_slurp(&sb, "etc/apt/sources.list.d/githubcli.list");
        osr_assert_true(
            strstr(list, "deb [signed-by=") != NULL
                && strstr(list,
                          "githubcli.gpg] https://cli.github.com/packages "
                          "stable main\n")
                       != NULL,
            "gh: the list trusts that key for this repo only");
        free(list);
        ran("apt-get install -y -q gh",
            "gh: and gh is then an apt package that upgrades with the system");

        osr_sb_write(&sb, "etc/apt/sources.list.d/githubcli.list",
                     "deb https://cli.github.com/packages stable main\n", 0644);
        build("provide_gh_apt");
        list = osr_sb_slurp(&sb, "etc/apt/sources.list.d/githubcli.list");
        osr_assert_true(strstr(list, "signed-by") == NULL,
                        "gh: a list that already names the repo is left "
                        "alone: a second signed-by for one repo is fatal to "
                        "apt 3.0");
        free(list);

        /* mkdir is a logging stub here: the directory is the fixture's. */
        osr_sb_mkdir(&sb, "etc/apt/preferences.d");
        build("provide_firefox_mozilla");
        ran("mkdir -p ROOT/etc/apt/preferences.d",
            "firefox: the pin directory is made first");
        ran("ROOT/etc/apt/keyrings/mozilla.asc",
            "firefox: Mozilla's armored key is kept as .asc, though its URL "
            "says .gpg");
        list = osr_sb_slurp(&sb, "etc/apt/preferences.d/mozilla");
        osr_assert_true(strstr(list, "Pin: origin packages.mozilla.org\n"
                                     "Pin-Priority: 1000\n")
                            != NULL,
                        "firefox: Mozilla's repo outranks the snap stub");
        free(list);
        ran("apt-get install -y -q firefox",
            "firefox: installed from it, upgraded by apt from then on");

        build("provide_chromium_xtradeb");
        list = osr_sb_slurp(&sb, "etc/apt/sources.list.d/xtradeb.list");
        osr_assert_true(strstr(list, "xtradeb/apps/ubuntu noble main") != NULL,
                        "chromium: Ubuntu takes the PPA, not the snap");
        free(list);
        list = osr_sb_slurp(&sb, "etc/apt/preferences.d/xtradeb");
        osr_assert_true(strstr(list, "Package: *\n"
                                     "Pin: release o=LP-PPA-xtradeb-apps\n"
                                     "Pin-Priority: 1\n")
                            != NULL,
                        "chromium: and nothing else comes from that PPA");
        free(list);

        build("provide_fastfetch_ppa");
        list = osr_sb_slurp(&sb, "etc/apt/sources.list.d/fastfetch.list");
        osr_assert_true(
            strstr(list, "fastfetch/ubuntu noble main") != NULL,
            "fastfetch: Ubuntu takes the maintainer's PPA for its own release");
        free(list);
        ran("apt-get install -y -q fastfetch",
            "fastfetch: installed from it by apt");

        build("provide_clang_format");
        list = osr_sb_slurp(&sb, "etc/apt/sources.list.d/apt.llvm.org.list");
        osr_assert_true(
            strstr(list, "https://apt.llvm.org/noble/ "
                         "llvm-toolchain-noble-23 main")
                != NULL,
            "clang-format: apt.llvm.org's suite for this release and major");
        free(list);
        ran("apt-get install -y -q clang-format-23",
            "clang-format: the versioned package is installed");
        ran("ln -sf /usr/bin/clang-format-23 /usr/local/bin/clang-format",
            "clang-format: and put on PATH under its plain name");

        osr_sb_env(&sb, "OSR_CODENAME", "stonking");
        osr_assert_true(build("provide_clang_format") == 0,
                        "clang-format: a release apt.llvm.org does not carry "
                        "is a warning, not a failure: the older one works");
        said("found no llvm-toolchain-stonking-23 on apt.llvm.org",
             "clang-format: naming the suite it looked for");
        did_not("apt-get", "clang-format: and nothing is installed");
        osr_sb_env(&sb, "OSR_CODENAME", "noble");

        build("provide_llvm");
        ran("apt-get install -y -q clang-23",
            "llvm: apt.llvm.org's versioned clang is installed");
        ran("apt-get install -y -q lld-23", "llvm: and its linker");
        ran("ln -sf /usr/bin/clang++-23 /usr/local/bin/clang++",
            "llvm: each tool goes on PATH under its plain name");
        ran("ln -sf /usr/bin/ld.lld-23 /usr/local/bin/ld.lld",
            "llvm: the linker too");

        /* stonking: apt.llvm.org has no suite, so LLVM's own release. */
        osr_sb_env(&sb, "OSR_CODENAME", "stonking");
        osr_sb_env(&sb, "OSR_LLVM_PREFIX", osr_sb_at(&sb, "opt/llvm-23"));
        osr_sb_write(&sb, "opt/llvm-23/bin/clang", "#!/bin/sh\n", 0755);
        osr_sb_write(&sb, "opt/llvm-23/.osr-version", "23.1.8\n", 0644);
        build("provide_clang_format_23");
        said("LLVM 23.1.8 already installed",
             "llvm: the newest 23.x final is picked, not 24-init or an rc");
        did_not(".tar.zst", "llvm: and a current tree downloads nothing");
        ran("ln -sf ROOT/opt/llvm-23/bin/clang-format "
            "/usr/local/bin/clang-format",
            "llvm: clang-format is linked out of the release tree");
        did_not("/usr/local/bin/clang++",
                "llvm: and clang-format-23 links nothing else");

        osr_sb_write(&sb, "opt/llvm-23/.osr-version", "23.1.7\n", 0644);
        build("provide_llvm");
        said("upgrading LLVM 23.1.7 -> 23.1.8",
             "llvm: an older tree in the major is upgraded, naming both");
        ran("https://github.com/llvm/llvm-project/releases/download/"
            "llvmorg-23.1.8/LLVM-23.1.8-Linux-X64.tar.zst",
            "llvm: from LLVM's own release asset for this arch");
        osr_sb_rm(&sb, "opt");
        osr_sb_env(&sb, "OSR_LLVM_PREFIX", "");
        osr_sb_env(&sb, "OSR_CODENAME", "noble");
    }

    /* ONLYOFFICE: the vendor's repository once, then a native install, which
     * is what upgrades it on a rerun. */
    {
        static const char deb[] = "etc/apt/sources.list.d/onlyoffice.list";
        char *file;

        osr_assert_rc(build("provide_onlyoffice"), 0, "onlyoffice: installs");
        file = osr_sb_slurp(&sb, deb);
        osr_assert_true(strstr(file, "signed-by=") != NULL
                            && strstr(file, "/repo/debian squeeze main")
                                   != NULL,
                        "onlyoffice: apt gets the vendor's repo, with its key");
        free(file);
        ran("onlyoffice-desktopeditors",
            "onlyoffice: by the name the package has there");
        build("provide_onlyoffice");
        did_not("GPG-KEY-ONLYOFFICE",
                "onlyoffice: a rerun does not add the repo again");

        osr_sb_env(&sb, "OSR_PKG", "dnf");
        osr_sb_env(&sb, "OSR_YUM_DIR", osr_sb_at(&sb, "etc/yum.repos.d"));
        osr_sb_mkdir(&sb, "etc/yum.repos.d");
        build("provide_onlyoffice");
        file = osr_sb_slurp(&sb, "etc/yum.repos.d/onlyoffice.repo");
        osr_assert_true(strstr(file, "gpgcheck=1\ngpgkey=https://") != NULL,
                        "onlyoffice: dnf checks packages against the key");
        free(file);
        ran("dnf -q makecache", "onlyoffice: and reads the new repo's list");
        ran("onlyoffice-desktopeditors", "onlyoffice: and dnf installs it");
        osr_sb_env(&sb, "OSR_PKG", "apt");
    }
    {
        char *file;

        build("provide_google_chrome");
        file = osr_sb_slurp(&sb, "etc/apt/sources.list.d/google-chrome.list");
        osr_assert_true(strstr(file, "https://dl.google.com/linux/"
                                     "chrome-stable/deb stable main")
                            != NULL,
                        "google-chrome: apt gets Google's repo");
        free(file);
        ran("google-chrome-stable", "google-chrome: and the package from it");

        osr_sb_env(&sb, "OSR_PKG", "dnf");
        build("provide_google_chrome");
        ran("google-chrome-stable", "google-chrome: dnf installs it too");
        build("provide_yandex_browser");
        file = osr_sb_slurp(&sb, "etc/yum.repos.d/yandex-browser.repo");
        osr_assert_true(strstr(file, "/yandex-browser/rpm/stable/x86_64")
                            != NULL,
                        "yandex-browser: dnf gets the vendor's rpm repo");
        free(file);
        ran("yandex-browser-stable", "yandex-browser: and the package from it");
        osr_sb_env(&sb, "OSR_PKG", "apt");

        build("provide_ladybird");
        file = osr_sb_slurp(&sb, "etc/apt/sources.list.d/ladybird.list");
        osr_assert_true(
            strstr(file, "https://apt.ladybird.org noble main") != NULL,
            "ladybird: apt gets the project's repo, for this release");
        free(file);

        build("provide_vscode_insiders");
        file = osr_sb_slurp(&sb, "etc/apt/sources.list.d/vscode.list");
        osr_assert_true(strstr(file, "https://packages.microsoft.com/repos/"
                                     "code stable main")
                            != NULL,
                        "vscode-insiders: apt gets Microsoft's repo");
        free(file);
        ran("code-insiders", "vscode-insiders: and the package from it");

        osr_assert_rc(build("provide_waydroid"), 0, "waydroid: installs");
        file = osr_sb_slurp(&sb, "etc/apt/sources.list.d/waydroid.list");
        osr_assert_true(strstr(file, "https://repo.waydro.id noble main")
                            != NULL,
                        "waydroid: the suite is this release's");
        free(file);
        osr_sb_rm(&sb, "etc/apt/sources.list.d/waydroid.list");
        osr_sb_env(&sb, "OFFLINE", "1");
        osr_assert_true(build("provide_waydroid") != 0,
                        "waydroid: a release without a suite stops it");
        osr_assert_absent(&sb, "etc/apt/sources.list.d/waydroid.list",
                          "waydroid: before apt gets a repo it cannot read");
        osr_sb_env(&sb, "OFFLINE", "");
    }
    osr_sb_env(&sb, "OSR_APT_DIR", "");

    /* No repository: the installed version comes from the package database,
     * spelled the way that package does. */
    osr_sb_stub_body(&sb, "apt-cache",
                     "printf '  Installed: %s\\n' \"${HAVE:-(none)}\"\n");
    build("provide_curseforge");
    said("installing CurseForge 1.342.0.45837", "curseforge: a first install");
    ran("CurseForge_1.342.0-45837_amd64.deb", "curseforge: the vendor's .deb");
    osr_sb_env(&sb, "HAVE", "1.342.0~45700-45700");
    build("provide_curseforge");
    said("upgrading CurseForge 1.342.0.45700 -> 1.342.0.45837",
         "curseforge: a newer build of one version is an upgrade");
    osr_sb_env(&sb, "HAVE", "1.342.0~45837-45837");
    build("provide_curseforge");
    did_not("_amd64.deb", "curseforge: the newest is left alone");

    osr_sb_env(&sb, "HAVE", "1.1.0");
    build("provide_luminance");
    said("upgrading Luminance 1.1.0 -> 1.2.3",
         "luminance: with no -cli to ask, the package database knows");
    ran("luminance-1.2.3.deb", "luminance: apt gets the .deb");
    osr_sb_env(&sb, "HAVE", "1.2.3-1");
    build("provide_luminance");
    did_not("luminance-1.2.3.deb", "luminance: the distro's revision is not "
                                   "part of the version");
    osr_sb_rm(&sb, "bin/apt-cache");

    /* ================================================================
     * 5. yazi -- a .zip holding TWO binaries, with a cargo fallback
     * ================================================================ */
    plant("yazi ya");
    build("provide_yazi_bin");
    ran("yazi-x86_64-unknown-linux-gnu.zip", "yazi: the release .zip");
    ran("/usr/local/bin/yazi", "yazi: the main binary is installed");
    ran("/usr/local/bin/ya",
        "yazi: and `ya` alongside it -- the plugin manager ships in the same "
        "archive and yazi's plugin commands are useless without it");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    plant("yazi ya");
    build("provide_yazi_bin");
    did_not("unzip",
            "yazi: an arch with no prebuilt asset does not download one");
    said("cargo",
         "yazi: it falls back to building from source instead of failing -- "
         "yazi is a Rust program and cargo can produce it anywhere");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");

    /* ================================================================
     * 6. zig -- a whole TREE, resolved out of an index
     * ================================================================ */
    plant("zig");
    build("provide_zig");
    ran("zig-x86_64-linux-0.15.1.tar.xz",
        "zig: with nothing pinned the newest release in the index is taken");
    ran("-C /usr/local/zig-0.15.1 --strip-components=1",
        "zig: it is a whole tree, so it unpacks into a versioned prefix");
    ran("ln -sf /usr/local/zig-0.15.1/zig /usr/local/bin/zig",
        "zig: and one symlink puts it on PATH -- which is also what makes an "
        "upgrade atomic and a rollback possible");

    osr_sb_env(&sb, "ZIG_VERSION", "0.14.1");
    plant("zig");
    build("provide_zig");
    ran("zig-linux-x86_64-0.14.1.tar.xz",
        "zig: a pinned version picks that release -- and note the asset naming "
        "is the OTHER one, which is why the index is read rather than the URL "
        "being composed");
    ran("mkdir -p /usr/local/zig-0.14.1",
        "zig: into its own prefix, beside any other version");
    osr_sb_env(&sb, "ZIG_VERSION", "");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    plant("zig");
    build("provide_zig");
    said("no zig tarball for arch riscv64",
         "zig: an arch the index has no tarball for stops with a clear reason");
    did_not("tar -xf", "zig: and nothing is unpacked");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");

    /* ================================================================
     * 7. The prebuilt community routes
     * ================================================================ */
    osr_sb_env(&sb, "OSR_PKG", "dnf");
    build("provide_ghostty_copr");
    ran("dnf copr enable -y scottames/ghostty",
        "ghostty on Fedora: the community COPR is enabled");
    ran("dnf install -y ghostty",
        "ghostty on Fedora: and then it is an ordinary package");
    osr_sb_env(&sb, "OSR_PKG", "apt");

    build("provide_ghostty_deb");
    ran("bash",
        "ghostty on Debian: upstream's own installer script is piped into a "
        "shell -- there is no .deb to fetch");

    /* ================================================================
     * 8. The builders that COMPILE
     * ================================================================ */
    plant_paths("chafa-1.2.3/configure");
    build("provide_chafa");
    ran("chafa-1.2.3.tar.xz", "chafa: a source tarball, not a binary release");
    ran("/releases/download/v1.2.3/chafa-1.2.3.tar.xz",
        "chafa: the URL keeps the tag as the release spells it, v and all, "
        "while the asset name drops the v");
    ran("configure --prefix=/usr/local",
        "chafa: configured into /usr/local, which is ours");
    ran("PKG_CONFIG_PATH=",
        "chafa: with a pkg-config path, so it finds the libraries it needs");
    ran("make -j4", "chafa: built with the parallelism the caller asked for");
    ran("sudo make", "chafa: and installed as root");

    osr_sb_stub_body(&sb, "chafa", "printf 'chafa version 1.2.3\\n'\n");
    plant_paths("chafa-1.2.3/configure");
    build("provide_chafa");
    did_not("configure",
            "chafa: a chafa at the newest release is left alone -- like fzf, "
            "this one's idempotency is a version, and a rebuild is minutes");
    said("already", "chafa: and the comparison is reported");
    osr_sb_rm(&sb, "bin/chafa");
    plant_paths("");

    plant_paths(
        "ueberzugpp-1.2.3/CMakeLists.txt=cmake_minimum_required(VERSION_3.10)");
    build("provide_ueberzugpp");
    ran("-DENABLE_OPENCV=OFF",
        "ueberzugpp: OpenCV is off -- it is an optional dependency that "
        "roughly triples the build and buys a terminal image viewer nothing");
    ran("jobs=4",
        "ueberzugpp: cmake's parallelism comes through the environment");
    ran("sudo cmake --install", "ueberzugpp: and it installs as root");

    plant_paths("");
    build("provide_ueberzugpp");
    did_not("cmake -S",
            "ueberzugpp: a tarball with no CMakeLists.txt is upstream having "
            "changed its layout, and configuring an empty tree would produce a "
            "confusing failure much later");

    osr_sb_env(&sb, "OSR_PKG", "pacman");
    build("provide_paru");
    ran("git clone --depth 1 https://aur.archlinux.org/paru.git",
        "paru: the chicken-and-egg AUR helper is cloned from the AUR directly");
    ran("sudo -u tester makepkg",
        "paru: and built AS THE USER -- makepkg refuses to run as root, so a "
        "build that escalated would simply stop");
    osr_sb_env(&sb, "OSR_PKG", "apt");

    /* ghostty from source bootstraps its own toolchain: it reads the exact
     * zig version its tree pins and installs THAT one before building. */
    plant_paths("ghostty-1.2.3/.zig-version=0.14.1");
    build("provide_ghostty");
    ran("zig-linux-x86_64-0.14.1.tar.xz",
        "ghostty: the zig version its own tree pins is what gets installed, "
        "not the newest -- ghostty does not build on a newer zig");
    ran("zig build -p /usr -Doptimize=ReleaseFast",
        "ghostty: and then it builds itself with it");
    plant_paths("");

    /* wezterm needs a Rust toolchain it will not install for itself: that is
     * a manifest-order decision, and saying so is more useful than a cargo
     * error 40 lines into a build. */
    build("provide_wezterm");
    said("install 'rust' before wezterm",
         "wezterm: with no cargo the builder stops and names the prerequisite "
         "rather than failing somewhere inside a build");
    did_not("git clone", "wezterm: and nothing is cloned first");

    /* ================================================================
     * 9. The chafa floor, one release either side
     *
     * modules/yazi.c checks the floor before it calls the builder (the fzf
     * floor is the same check in modules/zsh.c, see zsh_test), and a floor
     * that is off by one release is the worst kind of wrong: the box looks
     * correct, and the feature that needed the newer version fails silently
     * at the moment somebody uses it.
     * ================================================================ */
    {
        static const struct {
            const char *ver;
            int build_it;
            const char *why;
        } chafa_cases[] = {
            { "Chafa version 1.8.0", 1, "1.8.0 (Ubuntu 22.04) is replaced" },
            { "Chafa version 1.14.5", 1,
              "1.14.5 (Debian 13 / Ubuntu 24.04) is replaced: it has no --probe" },
            { "Chafa version 1.16.0", 0,
              "1.16.0, the exact minimum, is accepted" },
            { "Chafa version 1.18.2", 0, "1.18.2 (Arch/Void) is accepted" },
            { "Chafa version 2.0.0", 0,
              "2.0.0 is accepted: a major bump beats the minor floor" }
        };
        size_t i;
        /* yazi is current, and an accepted chafa is the latest release, so
         * only the chafa floor decides. */
        osr_sb_stub_body(&sb, "yazi", "printf 'Yazi 1.99.0\\n'\n");
        osr_sb_stub_body(&sb, "ya", "exit 0\n");
        for (i = 0; i < sizeof(chafa_cases) / sizeof(chafa_cases[0]); i++) {
            HStr body, label;
            hs_init(&body);
            hs_add(&body, "printf '");
            hs_add(&body, chafa_cases[i].ver);
            hs_add(&body, "\\n'\n");
            osr_sb_stub_body(&sb, "chafa", hs_text(&body));
            hs_reset(&body);
            hs_add(&body, "v");
            hs_add(&body, strrchr(chafa_cases[i].ver, ' ') + 1);
            osr_sb_env(&sb, "TAG",
                       chafa_cases[i].build_it ? "v1.99.0" : hs_text(&body));
            hs_free(&body);
            plant_paths("chafa-1.99.0/configure");
            osr_sb_reset(&sb);
            osr_sb_run_core(&sb, "module", "run", "yazi", (const char *)NULL);
            hs_init(&label);
            hs_add(&label, "chafa: ");
            hs_add(&label, chafa_cases[i].why);
            if (chafa_cases[i].build_it)
                ran("configure", hs_text(&label));
            else
                did_not("configure", hs_text(&label));
            hs_free(&label);
        }
        osr_sb_rm(&sb, "bin/chafa");
        osr_sb_env(&sb, "TAG", "");
        plant_paths("");
    }

    /* ================================================================
     * 10. amneziavpn -- a prebuilt route with a source fallback
     *
     * Upstream ships a QtIFW installer for some releases and not others, so
     * the builder tries the binary and falls back to compiling. Which route
     * it took is not cosmetic: the source build pulls conan and takes half an
     * hour, and taking it when a binary existed is a bug nobody reports.
     * ================================================================ */
    /* The QtIFW installer upstream ships inside the release tarball. It is
     * found by suffix, run, and then thrown away. */
    plant("");
    plant_paths("AmneziaVPN.bin");
    build("provide_amneziavpn");
    ran("install --root /opt/AmneziaVPN",
        "amneziavpn: the QtIFW installer is run headless into its own prefix");
    ran("ln -sf /opt/AmneziaVPN/AmneziaVPN /usr/local/bin/amneziavpn",
        "amneziavpn: and symlinked onto PATH");
    did_not("cmake",
            "amneziavpn: nothing is compiled while a ready binary exists");
    did_not("git clone", "amneziavpn: and nothing is checked out either");

    osr_sb_stub_body(&sb, "AmneziaVPN", "exit 0\n");
    build("provide_amneziavpn");
    said("AmneziaVPN already installed",
         "amneziavpn: an install under the client's own name counts");
    did_not("curl", "amneziavpn: and nothing is looked up or downloaded");
    did_not("install --root", "amneziavpn: nor installed over it");
    osr_sb_rm(&sb, "bin/AmneziaVPN");

    osr_sb_env(&sb, "OSR_ARCH", "riscv64");
    build("provide_amneziavpn");
    said("no AmneziaVPN release binary for arch riscv64",
         "amneziavpn: an arch with no prebuilt installer says so");
    did_not(
        "install --root",
        "amneziavpn: an arch with no prebuilt installer does not download one");
    ran("git clone",
        "amneziavpn: it falls back to the source build rather than stopping");
    osr_sb_env(&sb, "OSR_ARCH", "x86_64");
    plant_paths("");

    /* ================================================================
     * 11. Which session gets ueberzugpp at all
     *
     * modules/yazi.c installs the image adapter that yazi will actually use,
     * and yazi picks one from the session it finds itself in. Building
     * ueberzugpp on a box where yazi will use chafa is half an hour of cmake
     * for a binary nothing runs; NOT building it where yazi wants it leaves
     * image preview silently dead.
     *
     * The order matters as much as the answers: yazi checks X11 first, so a
     * box with both an X session and a stray Wayland variable is X11.
     * ================================================================ */
    {
        static const struct {
            const char *type;
            const char *display;
            const char *wayland;
            const char *compositor;
            int wants;
            const char *why;
        } sessions[] = {
            { "x11", ":0", "", "", 1, "an X11 session installs ueberzugpp" },
            { "", ":0", "", "", 1,
              "a bare DISPLAY with no XDG_SESSION_TYPE is still X11" },
            { "wayland", "", "wayland-0", "HYPRLAND_INSTANCE_SIGNATURE", 1,
              "Wayland under Hyprland: yazi routes to Ueberzug, so build it" },
            { "wayland", "", "wayland-0", "SWAYSOCK", 1,
              "Wayland under sway: the same" },
            { "wayland", "", "wayland-0", "", 0,
              "Wayland on a compositor yazi has no Ueberzug route for: it "
              "uses chafa, so nothing is built" },
            { "", "", "", "", 0,
              "headless -- a container or an ssh session -- uses chafa" },
            { "x11", ":0", "", "SWAYSOCK", 1,
              "X11 wins over a stray Wayland variable, because that is the "
              "order yazi itself checks in" }
        };
        size_t i;
        static const char *const compositor_vars[] = {
            "NIRI_SOCKET", "SWAYSOCK", "HYPRLAND_INSTANCE_SIGNATURE",
            "WAYFIRE_SOCKET", NULL
        };

        /* yazi and a new-enough chafa are already installed, so the module
         * reaches the adapter decision instead of stopping in a build. */
        /* yazi itself is current. */
        osr_sb_stub_body(&sb, "yazi", "printf 'Yazi 1.2.3\\n'\n");
        osr_sb_stub_body(&sb, "ya", "exit 0\n");
        osr_sb_stub_body(&sb, "chafa", "printf 'Chafa version 1.20.0\\n'\n");
        for (i = 0; i < sizeof(sessions) / sizeof(sessions[0]); i++) {
            HStr label;
            int v;
            osr_sb_env(&sb, "XDG_SESSION_TYPE", sessions[i].type);
            osr_sb_env(&sb, "DISPLAY", sessions[i].display);
            osr_sb_env(&sb, "WAYLAND_DISPLAY", sessions[i].wayland);
            for (v = 0; compositor_vars[v] != NULL; v++) {
                osr_sb_env(&sb, compositor_vars[v],
                           strcmp(compositor_vars[v], sessions[i].compositor)
                                   == 0
                               ? "/run/user/1000/sock"
                               : "");
            }
            osr_sb_reset(&sb);
            osr_sb_run_core(&sb, "module", "run", "yazi", (const char *)NULL);
            hs_init(&label);
            hs_add(&label, "yazi image adapter: ");
            hs_add(&label, sessions[i].why);
            if (sessions[i].wants)
                ran("ueberzugpp", hs_text(&label));
            else
                did_not("ueberzugpp", hs_text(&label));
            hs_free(&label);
        }

        /* Whatever the session, an adapter is always installed: chafa works
         * everywhere, including over ssh, and yazi with no adapter at all
         * shows nothing where a preview should be. */
        /* Whatever the session, chafa is the adapter that is always available
         * -- and here it is already new enough, so what the log shows is that
         * the module considered it rather than that it built one. */
        osr_assert_true(
            strstr(osr_sb_capture_both(&sb), "chafa") != NULL,
            "yazi image adapter: chafa is accounted for even headless -- it is "
            "the adapter that works everywhere, including over ssh");
    }

    /* ================================================================
     * 12. GPaste -- a version pinned to the RUNNING GNOME Shell
     *
     * A GNOME Shell extension is compiled against one Shell major and does
     * not load on another. So the tag is picked from what gnome-shell reports,
     * not from what is newest -- a Shell 45 box handed the v50 branch gets an
     * extension that never appears, with nothing anywhere saying why.
     * ================================================================ */
    {
        /* Upstream's tags, newest first with the majors interleaved, which is
         * the shape the API really returns. */
        osr_sb_stub_body(
            &sb, "curl",
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _prev=\n"
            "for _a in \"$@\"; do [ \"$_prev\" = \"-o\" ] && _dest=$_a; _prev=$_a; done\n"
            "if [ -z \"$_dest\" ]; then\n"
            "  printf '[{\"name\":\"v50.7\"},{\"name\":\"v50.6\"},{\"name\":\"v50.10\"},"
            "{\"name\":\"v45.11\"},{\"name\":\"v45.3\"},{\"name\":\"v45\"}]\\n'\n"
            "  exit 0\n"
            "fi\n"
            "printf 'payload\\n' >\"$_dest\"\n"
            "exit 0\n");
        osr_sb_stub_body(&sb, "meson",
                         "printf 'meson %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
        osr_sb_stub_body(&sb, "ninja",
                         "printf 'ninja %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
        osr_sb_stub_body(&sb, "gpaste-client", "exit 1\n");

        osr_sb_stub_body(&sb, "gnome-shell", "printf 'GNOME Shell 50.1\\n'\n");
        plant_paths("");
        build("provide_gpaste");
        ran("v50.10",
            "gpaste: a Shell 50 box gets the NEWEST v50 tag -- v50.10, not "
            "v50.7, which is what a lexical sort would have picked");
        did_not("v45.11", "gpaste: and never a tag from another major");

        osr_sb_stub_body(&sb, "gnome-shell", "printf 'GNOME Shell 45.9\\n'\n");
        build("provide_gpaste");
        ran("v45.11", "gpaste: a Shell 45 box gets the newest v45 tag");
        did_not(
            "v50.10",
            "gpaste: and NOT the newer v50 branch, which would not load at all");

        /* A Shell newer than any tag upstream has cut yet: the latest is the
         * best guess available, and better than refusing to install. */
        osr_sb_stub_body(&sb, "gnome-shell", "printf 'GNOME Shell 51.0\\n'\n");
        build("provide_gpaste");
        ran("v50.7",
            "gpaste: a Shell newer than every tag falls back to the LATEST "
            "RELEASE -- the first entry upstream lists, not the highest "
            "version-sorted tag, because at that point there is no major to "
            "match and what upstream calls current is the better guess");

        /* No gnome-shell at all: there is no major to compile against, and
         * guessing one produces an extension nothing can load. */
        osr_sb_rm(&sb, "bin/gnome-shell");
        osr_assert_true(
            build("provide_gpaste") != 0,
            "gpaste: with no gnome-shell the builder stops rather than guessing "
            "a major -- an extension built for the wrong Shell is silently dead");
    }

    hs_free(&p);
    osr_sb_free(&sb);
    return osr_finish();
}
