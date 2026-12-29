/* test/unit_c/apps_test.c -- the applications os-rice installs from a vendor
 * tarball, and the two that reconfigure something the distro already gave you.
 *
 * These are the modules with the least in common with each other, which is why
 * they share a file: each is one vendor's idea of how to ship software, and
 * what is asserted is that os-rice turns that into the same shape every time.
 *
 *   A VENDOR TARBALL (DataGrip, Telegram) is a whole self-contained tree.
 *   Unpacking it under /opt IS the supported install -- so the module owns one
 *   prefix, records the version in it, symlinks the launcher onto PATH, and
 *   writes the .desktop entry the vendor did not ship. The version stamp is
 *   what makes a rerun free: these downloads are hundreds of megabytes.
 *
 *   THUNDERBIRD uses its official tarball and themes every native profile.
 *   Its update checks the installed tree's version even when a distro launcher
 *   is already on PATH.
 *
 *   A PATCHED PACKAGE (Yandex Browser) keeps the vendor's .desktop entry and
 *   edits only its Exec line, because the rest of that entry is the vendor's
 *   to maintain.
 *
 * Hermetic: every prefix is inside the sandbox, curl serves canned metadata and
 * builds the tarball layout each vendor really ships, and nothing escalates
 * outside the sandbox.
 */
#include "../harness.c"

#include <time.h>
#include <utime.h>

static OsrSandbox sb;

static const char *at(const char *rel) { return osr_sb_at(&sb, rel); }

static char *read_rel(const char *rel) { return osr_sb_slurp(&sb, rel); }

static void holds(const char *rel, const char *needle, const char *label) {
    osr_assert_file(&sb, rel, needle, label);
}
static void lacks(const char *rel, const char *needle, const char *label) {
    char *got = read_rel(rel);
    osr_assert_true(strstr(got, needle) == NULL, label);
    free(got);
}
static void file_is(const char *rel, const char *expected, const char *label) {
    char *got = read_rel(rel);
    osr_assert_eq(expected, got, label);
    free(got);
}

/* joined -- "<a><b>", for an expectation that has to name a real sandbox path:
 * file contents are compared raw, unlike the argv log, which is scrubbed. */
static HStr joined_buf;
static const char *joined(const char *a, const char *b) {
    hs_reset(&joined_buf);
    hs_add(&joined_buf, a);
    hs_add(&joined_buf, b);
    return hs_text(&joined_buf);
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

/* tbsync -- the TbSync add-on fixture: write one at `xpi` ("stock" has the
 * patch sites, "changed" does not), or "read" its network code into `out`. */
static int tbsync(const char *xpi, const char *mode, const char *out) {
    HStr cmd;
    int rc;

    hs_init(&cmd);
    hs_add(&cmd, "python3 \"");
    hs_add(&cmd, hs_text(&sb.osr_root));
    hs_add(&cmd, "/test/unit_c/fixtures/tbsync-xpi.py\" \"");
    hs_add(&cmd, at(xpi));
    hs_add(&cmd, "\" ");
    hs_add(&cmd, mode);
    if (out != NULL) {
        hs_add(&cmd, " \"");
        hs_add(&cmd, at(out));
        hs_add(&cmd, "\"");
    }
    rc = system(hs_text(&cmd));
    hs_free(&cmd);
    return rc;
}

static int build(const char *fn) {
    osr_sb_reset(&sb);
    return osr_sb_run_core(&sb, "build", "run", fn, (const char *)NULL);
}
static int run_module(const char *name) {
    osr_sb_reset(&sb);
    return osr_sb_run_core(&sb, "module", "run", name, (const char *)NULL);
}

int main(void) {
    HStr p;

    osr_sb_init(&sb);
    hs_init(&p);
    hs_init(&joined_buf);

    osr_sb_env_ubuntu(&sb);
    hs_path(&p, hs_text(&sb.osr_root), "../config");
    osr_sb_env(&sb, "OSR_DOTFILES", hs_text(&p));
    hs_path(&p, hs_text(&sb.root), "scratch");
    osr_sb_mkdir(&sb, "scratch");
    osr_sb_env(&sb, "TMPDIR", hs_text(&p));
    /* Both vendor trees go inside the sandbox rather than into a real /opt. */
    osr_sb_env(&sb, "OSR_DATAGRIP_PREFIX", at("opt/datagrip"));
    osr_sb_env(&sb, "OSR_TELEGRAM_PREFIX", at("opt/telegram-desktop"));
    osr_sb_env(&sb, "OSR_SQLDEVELOPER_PREFIX", at("opt/sqldeveloper"));
    osr_sb_mask(&sb, "tmp.");

    osr_sb_stub_body(&sb, "dpkg", "exit 1\n");
    osr_sb_stub_body(&sb, "apt-mark", "exit 0\n");
    osr_sb_stub_body(&sb, "apt-get",
                     "printf 'apt-get %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
    osr_sb_stub_body(&sb, "update-desktop-database", "exit 0\n");
    /* Real tar and xz: these two builders unpack a tarball this test built,
     * and what is under test is what LANDS, not the tar argv. */
    osr_sb_real(&sb, "tar");
    osr_sb_real(&sb, "gzip");
    osr_sb_real(&sb, "xz");

    /* ================================================================
     * 1. DataGrip -- a JetBrains tarball
     * ================================================================ */
    /* curl answers the JetBrains releases feed, and where a download is asked
     * for it builds the layout the vendor really ships: DataGrip-<version>/ at
     * the root, product-info.json beside bin/. */
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _url=; _prev=\n"
            "for _a in \"$@\"; do\n"
            "  [ \"$_prev\" = \"-o\" ] && _dest=$_a\n"
            "  case \"$_a\" in http*) _url=$_a ;; esac\n"
            "  _prev=$_a\n"
            "done\n"
            "if [ -z \"$_dest\" ]; then\n"
            "  printf '{\"DG\":[{\"version\":\"%s\",\"downloads\":{"
            "\"linux\":{\"link\":\"https://download.jetbrains.com/datagrip/datagrip-%s.tar.gz\","
            "\"size\":1082236229},"
            "\"linuxARM64\":{\"link\":\"https://download.jetbrains.com/datagrip/datagrip-%s-aarch64.tar.gz\","
            "\"size\":1105857143}}}]}\\n' \"$DGVER\" \"$DGVER\" \"$DGVER\"\n"
            "  exit 0\n"
            "fi\n",
            "_stage=$TMPROOT/fake; rm -rf \"$_stage\"\n"
            "mkdir -p \"$_stage/DataGrip-$DGVER/bin\"\n"
            "printf '{\"name\":\"DataGrip\",\"version\":\"%s\",\"buildNumber\":\"262.9437.163\"}\\n' "
            "\"$DGVER\" >\"$_stage/DataGrip-$DGVER/product-info.json\"\n"
            "printf '#!/bin/sh\\n' >\"$_stage/DataGrip-$DGVER/bin/datagrip\"\n"
            "chmod +x \"$_stage/DataGrip-$DGVER/bin/datagrip\"\n"
            ": >\"$_stage/DataGrip-$DGVER/bin/datagrip.png\"\n",
            "tar -czf \"$_dest\" -C \"$_stage\" \"DataGrip-$DGVER\"\n"
            "exit 0\n",
            (const char *)NULL));
    osr_sb_env(&sb, "TMPROOT", hs_text(&sb.root));
    osr_sb_env(&sb, "DGVER", "2026.2.3");
    osr_sb_env(&sb, "OSR_DESKTOP_DIRS", at("usr/share/applications"));
    osr_sb_mkdir(&sb, "usr/share/applications");

    build("provide_datagrip");
    ran("datagrip-2026.2.3.tar.gz",
        "datagrip: the tarball URL comes out of the JetBrains feed, so no "
        "version is hard-coded anywhere");
    file_is(
        "opt/datagrip/product-info.json",
        "{\"name\":\"DataGrip\",\"version\":\"2026.2.3\",\"buildNumber\":\"262.9437.163\"}\n",
        "datagrip: the tree lands at the prefix, product-info.json and all -- "
        "that file IS the version stamp, so a rerun can read it back");
    ran("ln -sf ROOT/opt/datagrip/bin/datagrip /usr/local/bin/datagrip",
        "datagrip: the launcher is symlinked onto PATH from /usr/local/bin, "
        "which precedes /usr/bin and is also the builder's own probe");
    osr_assert_absent(
        &sb, "opt/.datagrip-staging",
        "datagrip: the staging directory is cleaned up rather than left in /opt");

    /* SS2, and it is worth about a gigabyte: a tree already at the current
     * version skips the download -- but the .desktop entry is still repaired,
     * because a box can lose one without losing the tree. */
    osr_sb_rm(&sb, "usr/share/applications");
    osr_sb_mkdir(&sb, "usr/share/applications");
    build("provide_datagrip");
    did_not(
        "datagrip-2026.2.3.tar.gz",
        "datagrip: a tree already at the current version skips the download "
        "entirely (§2) -- this one is about a gigabyte");
    said("already installed", "datagrip: and says why it did nothing");

    /* An upgrade whose last step fails leaves the version that worked. */
    osr_sb_rm(&sb, "bin/mv");
    osr_sb_stub_body(&sb, "mv",
                     "case \"$1\" in */DataGrip-*) exit 1 ;; esac\n"
                     "PATH=/usr/bin:/bin exec mv \"$@\"\n");
    osr_sb_env(&sb, "DGVER", "2026.2.4");
    osr_assert_rc(build("provide_datagrip"), 1,
                  "datagrip: an upgrade that cannot be put in place fails");
    osr_assert_true(
        strstr(h_slurp(at("opt/datagrip/product-info.json")), "2026.2.3")
            != NULL,
        "datagrip: and the old version is back at the prefix");
    osr_sb_rm(&sb, "bin/mv");
    osr_sb_real(&sb, "mv");
    osr_sb_env(&sb, "DGVER", "2026.2.3");

    /* An upgrade is recognised by the version in the tree, not by presence. */
    osr_sb_env(&sb, "DGVER", "2026.3.1");
    build("provide_datagrip");
    said(
        "upgrading DataGrip 2026.2.3 -> 2026.3.1",
        "datagrip: a newer release upgrades the tree, and names both versions");
    file_is(
        "opt/datagrip/product-info.json",
        "{\"name\":\"DataGrip\",\"version\":\"2026.3.1\",\"buildNumber\":\"262.9437.163\"}\n",
        "datagrip: and the tree is the new one afterwards");

    /* ================================================================
     * 2. Telegram -- a vendor tarball with its own updater
     * ================================================================ */
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _prev=\n"
            "for _a in \"$@\"; do [ \"$_prev\" = \"-o\" ] && _dest=$_a; _prev=$_a; done\n"
            "if [ -z \"$_dest\" ]; then\n"
            /* The vendor publishes the version as a redirect, so the probe is a
         * HEAD whose Location carries the tarball name. */
            "  printf 'HTTP/1.1 302 Found\\r\\nLocation: https://td.telegram.org/tlinux/tsetup.%s.tar.xz\\r\\n\\r\\n' \"$TGVER\"\n"
            "  printf 'HTTP/1.1 200 OK\\r\\nContent-Length: 77785992\\r\\n\\r\\n'\n"
            "  exit 0\n"
            "fi\n"
            "_stage=$TMPROOT/fake; rm -rf \"$_stage\"; mkdir -p \"$_stage/Telegram\"\n",
            "printf '#!/bin/sh\\n' >\"$_stage/Telegram/Telegram\"\n"
            "printf '#!/bin/sh\\n' >\"$_stage/Telegram/Updater\"\n"
            "chmod +x \"$_stage/Telegram/Telegram\" \"$_stage/Telegram/Updater\"\n"
            "tar -cJf \"$_dest\" -C \"$_stage\" Telegram\n"
            "exit 0\n",
            (const char *)NULL));
    osr_sb_env(&sb, "TGVER", "7.0.9");

    build("provide_telegram");
    ran("tsetup.7.0.9.tar.xz",
        "telegram: the version comes out of the vendor's redirect, not a "
        "hard-coded number");
    file_is(
        "opt/telegram-desktop/.osr-version", "7.0.9\n",
        "telegram: the version is stamped into the tree, because the vendor's "
        "tarball carries nothing that says which release it is");
    ran("ln -sf ROOT/opt/telegram-desktop/Telegram /usr/local/bin/telegram-desktop",
        "telegram: the binary is symlinked onto PATH");
    ran("chown -R tester ROOT/opt/telegram-desktop",
        "telegram: and the tree is handed to the USER -- Telegram ships its "
        "own updater, and a root-owned tree makes it fail silently forever");

    said("installing Telegram Desktop 7.0.9",
         "telegram: and the version being installed is named");

    build("provide_telegram");
    did_not(
        "curl -fsSL -o",
        "telegram: a tree already at that version downloads no tarball (§2) "
        "-- the version probe is a HEAD and still runs, which is how the "
        "module knows there is nothing newer to fetch");
    said("already installed", "telegram: and it says so");

    osr_sb_env(&sb, "TGVER", "7.1.0");
    build("provide_telegram");
    file_is("opt/telegram-desktop/.osr-version", "7.1.0\n",
            "telegram: a newer release upgrades the tree and restamps it");
    said("upgrading Telegram Desktop 7.0.9 -> 7.1.0",
         "telegram: naming both versions");

    /* ================================================================
     * 2b. DBDelve -- a tarball with its own per-user installer
     * ================================================================ */
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _prev=\n"
            "for _a in \"$@\"; do [ \"$_prev\" = \"-o\" ] && _dest=$_a; _prev=$_a; done\n"
            "if [ -z \"$_dest\" ]; then\n"
            "  printf '{\"tag_name\": \"v%s\"}\\n' \"$DBVER\"; exit 0\n"
            "fi\n",
            "_top=dbdelve-$DBVER-linux-x86_64\n"
            "_stage=$TMPROOT/fake; rm -rf \"$_stage\"; mkdir -p \"$_stage/$_top\"\n"
            "printf 'mkdir -p ~/.local/bin ~/.local/share/dbdelve\\n"
            "printf \"#!/bin/sh\\\\n\" >~/.local/bin/dbdelve\\n"
            "chmod +x ~/.local/bin/dbdelve\\n' >\"$_stage/$_top/install.sh\"\n"
            "tar -czf \"$_dest\" -C \"$_stage\" \"$_top\"\n"
            "exit 0\n",
            (const char *)NULL));
    osr_sb_env(&sb, "DBVER", "0.9.0");
    osr_sb_stub_body(&sb, "bash", "exec /bin/sh \"$@\"\n");
    build("provide_dbdelve");
    ran("dbdelve-0.9.0-linux-x86_64.tar.gz", "dbdelve: the release tarball");
    file_is("home/.local/share/dbdelve/.osr-version", "0.9.0\n",
            "dbdelve: its installer ran, and the version is stamped, because "
            "the binary reports none");

    build("provide_dbdelve");
    did_not("dbdelve-0.9.0-linux", "dbdelve: a current one downloads nothing");

    osr_sb_env(&sb, "DBVER", "0.10.0");
    build("provide_dbdelve");
    said("upgrading DBDelve 0.9.0 -> 0.10.0",
         "dbdelve: a newer release upgrades it, naming both versions");

    /* ================================================================
     * 3. Oracle SQL Developer -- a vendor zip plus a JDK it does not ship
     *
     * Oracle's Linux download is one platform-neutral zip whose name carries
     * the version, so the version comes off the download page rather than out
     * of a feed. The -no-jre zip has no Java in it: without a SetJavaHome
     * directive the launcher asks for a JDK path on stdin at first start.
     * ================================================================ */
    osr_sb_rm(&sb, "usr/share/applications");
    osr_sb_mkdir(&sb, "usr/share/applications");
    osr_sb_mkdir(&sb, "usr/lib/jvm/java-17-openjdk-amd64/bin");
    osr_sb_write(&sb, "usr/lib/jvm/java-17-openjdk-amd64/bin/java",
                 "#!/bin/sh\n", 0755);
    osr_sb_env(&sb, "OSR_SQLDEVELOPER_JVM_DIR", at("usr/lib/jvm"));
    osr_sb_real(&sb, "zip");
    osr_sb_real(&sb, "unzip");
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "_dest=; _head=; _prev=\n"
            "for _a in \"$@\"; do\n"
            "  [ \"$_prev\" = \"-o\" ] && _dest=$_a\n"
            "  case \"$_a\" in -I|--head) _head=1 ;; esac\n"
            "  _prev=$_a\n"
            "done\n"
            "if [ -n \"$_head\" ]; then\n"
            "  printf 'HTTP/1.1 200 OK\\r\\nContent-Length: 509841799\\r\\n\\r\\n'\n"
            "  exit 0\n"
            "fi\n"
            "if [ -z \"$_dest\" ]; then\n"
            /* The page links several artifacts; only the Linux/other-platforms
             * zip is the one this builder may pick. */
            "  printf '<a href=\"https://download.oracle.com/otn_software/java/sqldeveloper/"
            "sqldeveloper-%s-x64.exe\">Windows</a>\\n' \"$SDVER\"\n",
            "  printf '<a href=\"https://download.oracle.com/otn_software/java/sqldeveloper/"
            "sqldeveloper-%s-no-jre.zip\">Other Platforms</a>\\n' \"$SDVER\"\n"
            "  exit 0\n"
            "fi\n"
            "_stage=$TMPROOT/fake; rm -rf \"$_stage\"\n"
            "mkdir -p \"$_stage/sqldeveloper/sqldeveloper/bin\"\n"
            "printf 'VER_FULL=%s\\n' \"$SDVER\" "
            ">\"$_stage/sqldeveloper/sqldeveloper/bin/version.properties\"\n"
            "printf '# SetJavaHome /path/jdk\\nAddVMOption -Xmx2048M\\n' "
            ">\"$_stage/sqldeveloper/sqldeveloper/bin/jdk.conf\"\n",
            /* The conf the launcher actually reads: the jdk.conf beside it is
             * in nobody's include chain. */
            "printf 'IncludeConfFile ../../ide/bin/ide.conf\\n"
            "AddVMOption -Dprism.allowhidpi=false\\n' "
            ">\"$_stage/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf\"\n"
            "printf '#!/bin/bash\\n' >\"$_stage/sqldeveloper/sqldeveloper.sh\"\n"
            "printf '#!/bin/bash\\n' "
            ">\"$_stage/sqldeveloper/sqldeveloper/bin/sqldeveloper\"\n"
            ": >\"$_stage/sqldeveloper/icon.png\"\n"
            "( cd \"$_stage\" && zip -qr \"$_dest\" sqldeveloper )\n"
            "exit 0\n",
            (const char *)NULL));
    osr_sb_env(&sb, "SDVER", "26.2.0.186.2220");

    /* Two per-user confs left behind by an earlier install. The launcher reads
     * these AFTER the tree's jdk.conf, so the first one -- naming a JDK that is
     * gone -- is what makes a fresh install stall on the JDK prompt. */
    osr_sb_mkdir(&sb, "home/.sqldeveloper/26.2.0");
    osr_sb_write(
        &sb, "home/.sqldeveloper/26.2.0/product.conf",
        "AddVMOption -Xmx800M\nSetJavaHome /usr/lib/jvm/temurin-17-jdk\n",
        0644);
    osr_sb_mkdir(&sb, "home/.sqldeveloper/25.1.0");
    osr_sb_write(
        &sb, "home/.sqldeveloper/25.1.0/product.conf",
        joined("SetJavaHome ", at("usr/lib/jvm/java-17-openjdk-amd64")), 0644);

    build("provide_sqldeveloper");
    holds("home/.sqldeveloper/26.2.0/product.conf",
          "# SetJavaHome /usr/lib/jvm/temurin-17-jdk",
          "sqldeveloper: a per-user SetJavaHome naming a JDK that is gone is "
          "commented out -- it overrides jdk.conf, and the launcher answers a "
          "missing JDK with a stdin prompt that looks like a hang");
    holds("home/.sqldeveloper/26.2.0/product.conf", "AddVMOption -Xmx800M",
          "sqldeveloper: and the rest of that user's file is left as it was");
    lacks(
        "home/.sqldeveloper/25.1.0/product.conf", "# SetJavaHome",
        "sqldeveloper: a per-user pin to a JDK that DOES exist is deliberate, "
        "so it is left alone");
    ran("sqldeveloper-26.2.0.186.2220-no-jre.zip",
        "sqldeveloper: the zip URL comes off Oracle's download page, so no "
        "version is hard-coded anywhere");
    did_not(
        "sqldeveloper-26.2.0.186.2220-x64.exe",
        "sqldeveloper: and the Windows artifact linked on the same page is not "
        "the one that gets downloaded");
    file_is(
        "opt/sqldeveloper/sqldeveloper/bin/version.properties",
        "VER_FULL=26.2.0.186.2220\n",
        "sqldeveloper: the tree lands at the prefix; version.properties IS the "
        "version stamp, so a rerun can read it back");
    ran("tee /usr/local/bin/sqldeveloper",
        "sqldeveloper: the launcher reaches PATH as a WRAPPER, not a symlink -- "
        "sqldeveloper.sh locates its own tree with `dirname $0`, so through a "
        "symlink it would cd into /usr/local/bin/sqldeveloper/bin");
    did_not(
        "ln -sf ROOT/opt/sqldeveloper/sqldeveloper.sh /usr/local/bin/sqldeveloper",
        "sqldeveloper: and specifically not as a symlink");
    ran("rm -rf /usr/local/bin/sqldeveloper",
        "sqldeveloper: the PATH entry is removed before it is written -- tee "
        "follows a symlink, so an older install's symlink there would take the "
        "wrapper into the tree and make a script that execs itself");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        joined("SetJavaHome ", at("usr/lib/jvm/java-17-openjdk-amd64")),
        "sqldeveloper: the JDK is pinned -- the -no-jre zip ships no Java, and "
        "without this the launcher prompts on stdin for a path");
    lacks(
        "opt/sqldeveloper/sqldeveloper/bin/jdk.conf",
        joined("SetJavaHome ", at("usr/lib/jvm/java-17-openjdk-amd64")),
        "sqldeveloper: and NOT in the jdk.conf beside it, which looks like the "
        "right file but is in nobody's include chain -- the launcher reads "
        "sqldeveloper.conf -> ide/bin/ide.conf -> ide/bin/jdk.conf");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        "AddVMOption -Dprism.allowhidpi=false",
        "sqldeveloper: and the directives are APPENDED to what Oracle shipped, "
        "not written over their VM options");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        "AddVMOption -Dsun.java2d.xrender=false",
        "sqldeveloper: Java2D's XRender pipeline dies on XWayland with "
        "RenderBadPicture before the first window appears, so it is pinned off");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        "Add64VMOption -Xmx1024M",
        "sqldeveloper: the heap ceiling replaces ide.conf's -Xmx2G, and goes in "
        "as Add64VMOption because the launcher flushes that bucket LAST -- a "
        "plain AddVMOption -Xmx would be overridden by theirs");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        "Add64VMOption -XX:G1PeriodicGCInterval=300000",
        "sqldeveloper: and idle heap is handed back to the OS rather than held "
        "at the high-water mark");
    holds(
        "opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf",
        "Add64VMOption -XX:MinHeapFreeRatio=10",
        "sqldeveloper: paired with MaxHeapFreeRatio because the JVM refuses to "
        "start when the default Min (40) exceeds the Max we set");
    ran("tee /usr/share/applications/sqldeveloper.desktop",
        "sqldeveloper: the zip ships no .desktop entry, so one is written -- "
        "there is no environment override for that path, which is why this is "
        "read out of the argv log rather than off disk");
    osr_assert_absent(
        &sb, "opt/.sqldeveloper-staging",
        "sqldeveloper: the staging directory is cleaned up rather than left in /opt");

    /* SS2: half a gigabyte not re-downloaded. */
    build("provide_sqldeveloper");
    did_not(
        "-o ROOT/opt/.sqldeveloper",
        "sqldeveloper: a tree already at the current version downloads nothing "
        "(§2) -- this zip is about half a gigabyte");
    said("already installed", "sqldeveloper: and says why it did nothing");
    {
        char *conf =
            read_rel("opt/sqldeveloper/sqldeveloper/bin/sqldeveloper.conf");
        const char *first = strstr(conf, "\nSetJavaHome ");
        osr_assert_true(
            first != NULL && strstr(first + 1, "\nSetJavaHome ") == NULL,
            "sqldeveloper: and a rerun does not append the SetJavaHome line twice");
        free(conf);
    }

    osr_sb_env(&sb, "SDVER", "26.3.0.100.1200");
    build("provide_sqldeveloper");
    said(
        "upgrading SQL Developer 26.2.0.186.2220 -> 26.3.0.100.1200",
        "sqldeveloper: a newer release upgrades the tree, and names both versions");
    file_is("opt/sqldeveloper/sqldeveloper/bin/version.properties",
            "VER_FULL=26.3.0.100.1200\n",
            "sqldeveloper: and the tree is the new one afterwards");

    /* ================================================================
     * 4. Yandex Browser -- patch the vendor's own .desktop entry
     *
     * The flags exist because the browser is a memory hog on a small machine.
     * Rewriting the whole entry would mean maintaining the vendor's MIME
     * types, translations and actions forever, so only Exec is touched.
     * ================================================================ */
    osr_sb_rm(&sb, "usr/share/applications");
    osr_sb_mkdir(&sb, "usr/share/applications");
    osr_sb_write(&sb, "usr/share/applications/yandex-browser.desktop",
                 "[Desktop Entry]\n"
                 "Name=Yandex Browser\n"
                 "Exec=/usr/bin/yandex-browser-stable %U\n"
                 "Icon=yandex-browser\n"
                 "Type=Application\n"
                 "\n"
                 "[Desktop Action new-window]\n"
                 "Name=New Window\n"
                 "Exec=/usr/bin/yandex-browser-stable\n",
                 0644);
    /* The switch list is one file in the dotfiles, so the module has ONE copy
     * of it rather than a list smeared through the module. Pointed at a
     * sandbox copy here so the scenario states its own flags. */
    osr_sb_write(&sb, "dotfiles/yandex-browser/flags.conf",
                 "# a comment explaining the next line\n"
                 "--process-per-site\n"
                 "--renderer-process-limit=4\r\n"
                 "--incognito\n",
                 0644);
    osr_sb_env(&sb, "OSR_DOTFILES", at("dotfiles"));
    osr_sb_env(&sb, "OSR_DESKTOP_DIRS", at("usr/share/applications"));

    run_module("yandex-browser");
    holds("home/.local/share/applications/yandex-browser.desktop",
          "--process-per-site",
          "yandex: the low-RAM flags reach the Exec line");
    holds("home/.local/share/applications/yandex-browser.desktop",
          "--incognito %U",
          "yandex: and they land BEFORE the %U field code, which has to stay "
          "last or the URL is passed as a flag");
    holds(
        "home/.local/share/applications/yandex-browser.desktop",
        "Name=Yandex Browser",
        "yandex: the rest of the entry is left exactly as the vendor packaged "
        "it -- the patched copy goes into the USER's applications directory, "
        "which XDG ranks above the system one, so the vendor's own file is "
        "never touched and a package update cannot fight it (§5)");
    lacks(
        "home/.local/share/applications/yandex-browser.desktop",
        "# a comment explaining",
        "yandex: comments in flags.conf are stripped rather than passed to the "
        "browser as switches");
    holds("home/.local/share/applications/yandex-browser.desktop",
          "--renderer-process-limit=4 --incognito",
          "yandex: a CRLF line ending in flags.conf is a separator, not a CR "
          "inside the Exec line");
    holds("home/.local/share/applications/yandex-browser.desktop",
          "[Desktop Action new-window]", "yandex: the action entries survive");

    osr_sb_rm(&sb, "usr/share/applications/yandex-browser.desktop");
    run_module("yandex-browser");
    said(
        "low-RAM flags",
        "yandex: with no .desktop entry to patch it warns rather than silently "
        "doing nothing -- the flags are the whole point of the module");

    /* ================================================================
     * 3b. autoscroll -- middle-click autoscroll in both engine families
     *
     * The Chromium half rides the SAME launcher patch as the low-RAM flags,
     * which is the interesting case: whichever module runs second must add its
     * switches to the copy the first one wrote, not replace it.
     * ================================================================ */
    osr_sb_rm(&sb, "usr/share/applications");
    osr_sb_rm(&sb, "home/.local/share/applications");
    osr_sb_mkdir(&sb, "usr/share/applications");
    osr_sb_write(&sb, "usr/share/applications/yandex-browser.desktop",
                 "[Desktop Entry]\n"
                 "Name=Yandex Browser\n"
                 "Exec=/usr/bin/yandex-browser-stable %U\n",
                 0644);
    osr_sb_write(&sb, "usr/share/applications/chromium.desktop",
                 "[Desktop Entry]\n"
                 "Name=Chromium\n"
                 "Exec=/usr/bin/chromium %U\n",
                 0644);
    /* A profile the browser has already made, named through profiles.ini the
     * way a real Firefox root names it. */
    osr_sb_mkdir(&sb, "home/.mozilla/firefox/abc123.default-release");
    osr_sb_write(
        &sb, "home/.mozilla/firefox/profiles.ini",
        "[Profile0]\nName=default-release\nPath=abc123.default-release\n",
        0644);

    run_module("yandex-browser");
    run_module("autoscroll");
    holds(
        "home/.local/share/applications/chromium.desktop",
        "Exec=/usr/bin/chromium --enable-blink-features=MiddleClickAutoscroll %U",
        "autoscroll: the Blink feature is a command-line switch only, so it "
        "goes into the launcher, before the %U field code");
    holds(
        "home/.local/share/applications/yandex-browser.desktop",
        "--enable-blink-features=MiddleClickAutoscroll",
        "autoscroll: a browser two modules both patch is patched on top of the "
        "copy the first one wrote");
    holds(
        "home/.local/share/applications/yandex-browser.desktop",
        "--process-per-site",
        "autoscroll: and the other module's switches survive that -- the user "
        "copy is the source when there is one");
    holds("home/.mozilla/firefox/abc123.default-release/user.js",
          "user_pref(\"general.autoScroll\", true);",
          "autoscroll: the Firefox half is a pref, ensured in every profile "
          "profiles.ini names");
    holds("home/.mozilla/firefox/abc123.default-release/user.js",
          "user_pref(\"middlemouse.paste\", false);",
          "autoscroll: with the primary-selection paste that owns the same "
          "button turned off, or the click pastes instead of scrolling");

    osr_sb_write(&sb, "home/.mozilla/firefox/abc123.default-release/user.js",
                 "user_pref(\"a\", 1);", 0644);
    run_module("autoscroll");
    holds("home/.mozilla/firefox/abc123.default-release/user.js",
          "user_pref(\"a\", 1);\nuser_pref(",
          "autoscroll: a pref lands on a line of its own, even after a user.js "
          "that ends without a newline");

    run_module("autoscroll");
    file_is(
        "home/.local/share/applications/chromium.desktop",
        "[Desktop Entry]\n"
        "X-OSR-Flags-autoscroll=--enable-blink-features=MiddleClickAutoscroll\n"
        "Name=Chromium\n"
        "Exec=/usr/bin/chromium --enable-blink-features=MiddleClickAutoscroll %U\n",
        "autoscroll: a rerun is a no-op -- a launcher already carrying the "
        "switch is left alone rather than stamped twice, and the key naming "
        "whose switches those are rides along");

    /* The bug this key exists for: the copy used to be its own input, so every
     * run appended the CURRENT flag list on top of whatever an earlier run had
     * left there. Change the list and both the new and the abandoned switches
     * ended up on the command line -- on the real machine, four stacked copies
     * including an --enable-low-end-device-mode the config had since dropped.
     */
    osr_sb_rm(&sb, "home/.local/share/applications");
    osr_sb_write(&sb, "dotfiles/yandex-browser/flags.conf",
                 "--process-per-site\n--renderer-process-limit=4\n", 0644);
    run_module("yandex-browser");
    osr_sb_write(&sb, "dotfiles/yandex-browser/flags.conf",
                 "--media-cache-size=33554432\n", 0644);
    run_module("yandex-browser");
    file_is(
        "home/.local/share/applications/yandex-browser.desktop",
        "[Desktop Entry]\n"
        "X-OSR-Flags-yandex-browser=--media-cache-size=33554432\n"
        "Name=Yandex Browser\n"
        "Exec=/usr/bin/yandex-browser-stable --media-cache-size=33554432 %U\n",
        "yandex-browser: a switch dropped from flags.conf is gone from the "
        "launcher on the next run -- the copy is rebuilt from the vendor's "
        "file, never from itself");

    run_module("autoscroll");
    run_module("yandex-browser");
    file_is(
        "home/.local/share/applications/yandex-browser.desktop",
        "[Desktop Entry]\n"
        "X-OSR-Flags-autoscroll=--enable-blink-features=MiddleClickAutoscroll\n"
        "X-OSR-Flags-yandex-browser=--media-cache-size=33554432\n"
        "Name=Yandex Browser\n"
        "Exec=/usr/bin/yandex-browser-stable "
        "--enable-blink-features=MiddleClickAutoscroll "
        "--media-cache-size=33554432 %U\n",
        "yandex-browser: and the other module's switches survive that rebuild, "
        "in an order that does not depend on which module ran last");

    osr_sb_rm(&sb, "usr/share/applications");
    osr_sb_rm(&sb, "home/.mozilla");
    osr_sb_mkdir(&sb, "usr/share/applications");
    run_module("autoscroll");
    said("not applied anywhere",
         "autoscroll: with no launcher and no profile it warns rather than "
         "reporting success having changed nothing");

    /* ================================================================
     * 3c. Thunderbird -- install, update and re-theme the official build.
     * ================================================================ */
    hs_path(&p, hs_text(&sb.osr_root), "../config");
    osr_sb_env(&sb, "OSR_DOTFILES", hs_text(&p));
    osr_sb_env(&sb, "OSR_THEME", "xin");
    hs_path(&p, hs_text(&sb.osr_root), "themes/xin");
    osr_sb_env(&sb, "OSR_THEME_DIR", hs_text(&p));
    osr_sb_env(&sb, "OSR_THUNDERBIRD_PREFIX", at("opt/thunderbird"));
    osr_sb_env(&sb, "TBVER", "160.0");
    osr_sb_real(&sb, "flock");
    osr_sb_real(&sb, "python3");
    osr_sb_stub(&sb, "chown", 0);
    osr_sb_mkdir(&sb, "usr/local/bin");
    osr_sb_mkdir(&sb, "usr/local/share/applications");
    osr_sb_stub_body(&sb, "mkdir",
                     "[ \"$3\" = /usr/local/share/applications ] && exit 0\n"
                     "exec /bin/mkdir \"$@\"\n");
    osr_sb_stub_body(&sb, "ln",
                     "[ \"$3\" = /usr/local/bin/thunderbird ] && "
                     "exec /bin/ln \"$1\" \"$2\" \"$TMPROOT$3\"\n"
                     "exec /bin/ln \"$@\"\n");
    osr_sb_stub_body(
        &sb, "tee",
        "[ \"$1\" = /usr/local/share/applications/thunderbird.desktop ] && "
        "exec /usr/bin/tee \"$TMPROOT$1\"\n"
        "exec /usr/bin/tee \"$@\"\n");
    osr_sb_stub_body(&sb, "thunderbird", "exit 97\n");
    osr_sb_stub_body(&sb, "snap",
                     "printf 'snap %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
    osr_sb_write(
        &sb, "fake-thunderbird",
        "#!/bin/sh\n"
        "[ \"$1\" = -CreateProfile ] || exit 1\n"
        "mkdir -p \"$XDG_CONFIG_HOME/thunderbird/aaa.default\"\n"
        "printf '[Profile0]\\nPath=aaa.default\\n' >\"$XDG_CONFIG_HOME/thunderbird/profiles.ini\"\n",
        0755);
    osr_sb_stub_body(
        &sb, "curl",
        osr_sb_cat(
            &sb,
            "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
            "case \"$1\" in\n"
            "  -fsSLI) printf 'HTTP/1.1 302 Found\\r\\nLocation: https://download-installer.cdn.mozilla.net/"
            "pub/thunderbird/releases/%s/linux-x86_64/en-US/thunderbird-%s.tar.xz\\r\\n\\r\\n' "
            "\"$TBVER\" \"$TBVER\" ;;\n"
            "  -fsSL)\n"
            "    if [ \"$TB_BROKEN\" = 1 ]; then printf bogus >\"$3\"; exit 0; fi\n"
            "    stage=$TMPROOT/fake-tb; rm -rf \"$stage\"; mkdir -p \"$stage/thunderbird\"\n",
            "    cp \"$TMPROOT/fake-thunderbird\" \"$stage/thunderbird/thunderbird\"\n"
            "    printf '[App]\\nVersion=%s\\n' \"$TBVER\" >\"$stage/thunderbird/application.ini\"\n"
            "    [ \"$TBVER\" = 160.0 ] && touch \"$stage/thunderbird/obsolete\"\n"
            "    python3 \"$OSR_ROOT/test/unit_c/fixtures/thunderbird-omni.py\" "
            "\"$stage/thunderbird/omni.ja\" \"$TBVER\" || exit 1\n"
            "    tar -cJf \"$3\" -C \"$stage\" thunderbird ;;\n"
            "  *) exit 1 ;;\n"
            "esac\n",
            (const char *)NULL));

    osr_sb_rm(&sb, "home");
    osr_sb_mkdir(&sb, "home");
    osr_assert_true(run_module("thunderbird") == 0,
                    "thunderbird: fresh Ubuntu install");
    ran("apt-get install", "thunderbird: installs its apt runtime");
    ran("libgtk-3-0t64 libasound2t64",
        "thunderbird: Noble uses the t64 runtime packages");
    ran("curl -fsSL -o", "thunderbird: fetches Mozilla's release tarball");
    said("applied the Thunderbird LDAP photo patch",
         "thunderbird: fresh installs patch the bundled LDAP code");
    did_not("snap remove",
            "thunderbird: preserves the snap and its separate profile");
    holds("opt/thunderbird/application.ini", "Version=160.0",
          "thunderbird: first release lands under the prefix");
    holds("usr/local/share/applications/thunderbird.desktop", "/thunderbird %u",
          "thunderbird: the desktop entry points to the official binary");
    osr_assert_true(access(at("usr/local/bin/thunderbird"), X_OK) == 0,
                    "thunderbird: the launcher resolves to an executable");
    holds(
        "home/.config/thunderbird/aaa.default/chrome/userChrome.css",
        "--osr-accent: #f0424b",
        "thunderbird: the first profile gets the palette before first launch");
    osr_assert_true(
        access(at("home/.config/thunderbird/aaa.default/extensions/"
                  "ews-quota@os-rice.xpi"),
               R_OK)
            == 0,
        "thunderbird: the first profile gets the Exchange quota add-on");
    osr_assert_true(
        access(at("home/.config/thunderbird/aaa.default/extensions/"
                  "reply-chain@os-rice.xpi"),
               R_OK)
            == 0,
        "thunderbird: the first profile gets the reply chain add-on");
    osr_assert_true(
        access(at("home/.config/thunderbird/aaa.default/extensions/"
                  "full-conversation@os-rice.xpi"),
               R_OK)
            == 0,
        "thunderbird: the first profile gets the full conversation add-on");

    osr_sb_mkdir(&sb, "home/.config/thunderbird/bbb.work");
    osr_sb_write(&sb, "home/.config/thunderbird/profiles.ini",
                 "[Profile0]\nPath=aaa.default\n\n[Profile1]\nPath=bbb.work\n",
                 0644);
    osr_sb_rm(&sb, "usr/local/bin/thunderbird");
    osr_assert_true(run_module("thunderbird") == 0,
                    "thunderbird: same-release rerun");
    did_not("curl -fsSL -o",
            "thunderbird: the installed version skips the archive download");
    osr_assert_true(access(at("home/.config/thunderbird/bbb.work/extensions/"
                              "ews-quota@os-rice.xpi"),
                           R_OK)
                        == 0,
                    "thunderbird: a rerun brings the add-on to a new profile");
    osr_assert_absent(
        &sb,
        "home/.config/thunderbird/aaa.default/extensions/ews-quota@os-rice.xpi.bak",
        "thunderbird: no backup copy lands beside the add-on");
    osr_assert_true(access(at("usr/local/bin/thunderbird"), X_OK) == 0,
                    "thunderbird: a same-release rerun repairs the launcher");
    osr_assert_true(strstr(osr_sb_capture_both(&sb), "LDAP photo patch")
                        == NULL,
                    "thunderbird: a patched archive is left alone");

    osr_assert_true(
        rename(at("fake-tb/thunderbird/omni.ja"), at("opt/thunderbird/omni.ja"))
            == 0,
        "thunderbird: simulate a stock archive at the installed version");
    osr_sb_write(&sb, "home/.config/thunderbird/aaa.default/compatibility.ini",
                 "[Compatibility]\nLastVersion=160.0\n", 0644);
    osr_assert_true(run_module("thunderbird") == 0,
                    "thunderbird: retrofit the current version");
    did_not("curl -fsSL -o",
            "thunderbird: retrofitting does not download the archive");
    said("applied the Thunderbird LDAP photo patch",
         "thunderbird: current releases get patched on a rerun");
    holds(
        "home/.config/thunderbird/aaa.default/compatibility.ini",
        "InvalidateCaches=1",
        "thunderbird: the next launch reloads the code even when its build ID is unchanged");
    osr_assert_absent(
        &sb, "home/.config/thunderbird/bbb.work/compatibility.ini",
        "thunderbird: skips cache invalidation for an unused profile");

    osr_sb_env(&sb, "OSR_DISTRO", "debian");
    osr_sb_env(&sb, "OSR_CODENAME", "trixie");
    osr_sb_env(&sb, "OSR_VERSION_ID", "13");
    osr_sb_env(&sb, "TBVER", "161.0");
    osr_sb_write(&sb, "home/.config/thunderbird/aaa.default/prefs.js",
                 "// existing profile\n", 0644);
    osr_assert_true(run_module("thunderbird") == 0,
                    "thunderbird: Debian update path");
    said("applied the Thunderbird LDAP photo patch",
         "thunderbird: the patch survives a release upgrade");
    file_is("home/.config/thunderbird/aaa.default/prefs.js",
            "// existing profile\n",
            "thunderbird: an update preserves existing profile data");
    holds("opt/thunderbird/application.ini", "Version=161.0",
          "thunderbird: newer release replaces the tree");
    osr_assert_absent(&sb, "opt/thunderbird/obsolete",
                      "thunderbird: stale release files are removed");
    osr_sb_env(&sb, "TBVER", "162.0");
    osr_sb_env(&sb, "TB_BROKEN", "1");
    osr_assert_true(run_module("thunderbird") != 0,
                    "thunderbird: rejects a corrupt update");
    holds(
        "opt/thunderbird/application.ini", "Version=161.0",
        "thunderbird: a corrupt update leaves the last good release installed");
    osr_sb_env(&sb, "TB_BROKEN", "0");
    osr_sb_stub_body(
        &sb, "mv",
        "case \"$3\" in */.thunderbird-*/thunderbird) exit 1 ;; esac\n"
        "exec /bin/mv \"$@\"\n");
    osr_assert_true(run_module("thunderbird") != 0,
                    "thunderbird: a failed replacement is reported");
    holds("opt/thunderbird/application.ini", "Version=161.0",
          "thunderbird: failed rename restores the old release");
    osr_sb_real(&sb, "mv");

    osr_sb_env(&sb, "TBVER", "163.0");
    osr_assert_true(
        run_module("thunderbird") == 0,
        "thunderbird: an incompatible photo patch does not block a release");
    said("could not apply the Thunderbird LDAP photo patch",
         "thunderbird: warns when upstream code has changed");
    holds(
        "opt/thunderbird/application.ini", "Version=163.0",
        "thunderbird: publishes the stock release when the patch is incompatible");

    {
        static const char xpi[] = "home/.config/thunderbird/bbb.work/"
                                  "extensions/eas4tbsync@jobisoft.de.xpi";
        static const char staged[] =
            "home/.config/thunderbird/bbb.work/.osr-eas4tbsync.xpi";
        struct stat before, after;
        struct utimbuf newer, installed;

        osr_sb_write(&sb, "home/.config/thunderbird/bbb.work/compatibility.ini",
                     "[Compatibility]\nLastVersion=163.0\n", 0644);
        /* Newer than omni.ja: only the TbSync patch may ask for a reload. */
        newer.actime = newer.modtime = time(NULL) + 3600;
        osr_assert_true(
            utime(at("home/.config/thunderbird/bbb.work/compatibility.ini"),
                  &newer)
                == 0,
            "thunderbird: the profile was used after the release landed");
        osr_sb_write(&sb, staged, "left by an interrupted run", 0644);
        osr_sb_mkdir(&sb, "home/.config/thunderbird/bbb.work/extensions");
        installed.actime = installed.modtime = 1000000000;
        osr_assert_true(tbsync(xpi, "stock", NULL) == 0
                            && utime(at(xpi), &installed) == 0,
                        "thunderbird: write a TbSync add-on fixture");
        osr_assert_true(run_module("thunderbird") == 0,
                        "thunderbird: rerun with TbSync installed");
        said("applied the TbSync Exchange login retry patch",
             "thunderbird: TbSync retries a rejected login before it pauses");
        osr_assert_true(
            stat(at(xpi), &after) == 0 && after.st_mtime == 1000000000,
            "thunderbird: the patched TbSync keeps the compatibility "
            "Thunderbird knows, so it keeps its file time");
        osr_assert_true(tbsync(xpi, "read", "network.mjs") == 0,
                        "thunderbird: the patched TbSync is a valid add-on");
        holds("network.mjs", "await authRetryDelay();",
              "thunderbird: the patched TbSync carries the retry");
        holds("home/.config/thunderbird/bbb.work/compatibility.ini",
              "InvalidateCaches=1",
              "thunderbird: the next launch loads the patched TbSync");
        osr_assert_absent(
            &sb, staged, "thunderbird: the staged TbSync replaces the old one");

        osr_assert_true(stat(at(xpi), &before) == 0,
                        "thunderbird: the patched TbSync is in place");
        osr_assert_true(run_module("thunderbird") == 0,
                        "thunderbird: rerun with TbSync patched");
        osr_assert_true(strstr(osr_sb_capture_both(&sb), "TbSync") == NULL
                            && stat(at(xpi), &after) == 0
                            && after.st_ino == before.st_ino,
                        "thunderbird: a patched TbSync is left alone");

        osr_assert_true(tbsync(xpi, "older", NULL) == 0,
                        "thunderbird: write a TbSync an older os-rice patched");
        osr_assert_true(stat(at(xpi), &before) == 0,
                        "thunderbird: the older patch is in place");
        osr_assert_true(run_module("thunderbird") == 0,
                        "thunderbird: rerun over an older TbSync patch");
        said("could not apply the TbSync Exchange login retry patch",
             "thunderbird: warns about a TbSync patched differently");
        osr_assert_true(stat(at(xpi), &after) == 0
                            && after.st_ino == before.st_ino,
                        "thunderbird: never patches a patched TbSync twice");

        osr_assert_true(tbsync(xpi, "changed", NULL) == 0,
                        "thunderbird: write a TbSync release with other code");
        osr_assert_true(
            run_module("thunderbird") == 0,
            "thunderbird: a TbSync the patch does not fit blocks nothing");
        said("could not apply the TbSync Exchange login retry patch",
             "thunderbird: warns when TbSync has changed");
        osr_assert_true(tbsync(xpi, "read", "network.mjs") == 0,
                        "thunderbird: a changed TbSync stays a valid add-on");
        holds("network.mjs", "Changed upstream code",
              "thunderbird: a changed TbSync is left as shipped");
        osr_assert_absent(&sb, staged,
                          "thunderbird: a failed patch leaves nothing staged");
    }

    /* A machine upgraded from older Thunderbird still uses its legacy root. */
    osr_assert_true(
        rename(at("home/.config/thunderbird"), at("home/.thunderbird")) == 0,
        "thunderbird: simulate a legacy profile root");
    osr_sb_env(&sb, "OSR_THEME_ONLY", "1");
    osr_sb_env(&sb, "OSR_THEME", "rosemary");
    hs_path(&p, hs_text(&sb.osr_root), "themes/rosemary");
    osr_sb_env(&sb, "OSR_THEME_DIR", hs_text(&p));
    osr_assert_true(run_module("thunderbird") == 0,
                    "thunderbird: theme-only rerun");
    did_not("curl ", "thunderbird: switching themes never checks for updates");
    did_not("apt-get ", "thunderbird: switching themes leaves apt alone");
    osr_assert_true(
        strstr(osr_sb_capture_both(&sb), "LDAP photo patch") == NULL,
        "thunderbird: a theme switch does not try to patch the app");
    osr_assert_true(strstr(osr_sb_capture_both(&sb), "TbSync") == NULL,
                    "thunderbird: a theme switch leaves TbSync alone");
    osr_sb_env(&sb, "OSR_THEME_ONLY", "");
    osr_sb_env_ubuntu(&sb);
    {
        static const char *const profiles[] = { "aaa.default", "bbb.work",
                                                NULL };
        int i;
        for (i = 0; profiles[i] != NULL; i++) {
            HStr js, css, label;
            hs_init(&js);
            hs_init(&css);
            hs_init(&label);
            hs_add(&js, "home/.thunderbird/");
            hs_add(&js, profiles[i]);
            hs_add(&js, "/user.js");
            hs_add(&css, "home/.thunderbird/");
            hs_add(&css, profiles[i]);
            hs_add(&css, "/chrome/userChrome.css");

            hs_reset(&label);
            hs_add(&label, profiles[i]);
            hs_add(&label, ": user.js enables the userChrome.css customisation "
                           "Thunderbird disables by default");
            holds(hs_text(&js),
                  "toolkit.legacyUserProfileCustomizations.stylesheets\", true",
                  hs_text(&label));

            hs_reset(&label);
            hs_add(&label, profiles[i]);
            hs_add(&label, ": user.js turns on the native Exchange backend");
            holds(hs_text(&js), "mail.ews.enabled\", true", hs_text(&label));

            hs_reset(&label);
            hs_add(&label, profiles[i]);
            hs_add(&label, ": the theme's chrome colours are installed -- BOTH "
                           "profiles, because a user with two would otherwise "
                           "get one themed and one not");
            holds(hs_text(&css), "--osr-accent: #f15495", hs_text(&label));
            lacks(hs_text(&css), "{{",
                  "thunderbird: every palette variable was rendered");

            hs_free(&js);
            hs_free(&css);
            hs_free(&label);
        }
    }
    /* ================================================================
     * 3c. Zen Browser -- a release tarball on a distro with no package
     *
     * Zen runs no apt repo, so on Debian and Ubuntu the release tarball goes
     * into its own prefix, owned by the user so its updater works, with a
     * menu entry and a command on PATH. A rerun compares the tree's
     * application.ini with the newest release.
     * ================================================================ */
    osr_sb_env(&sb, "OSR_ZEN_PREFIX", at("opt/zen"));
    osr_sb_env(&sb, "ZENVER", "1.26b");
    osr_sb_stub_body(&sb, "ln",
                     "case \"$3\" in /usr/local/bin/*) "
                     "exec /bin/ln \"$1\" \"$2\" \"$TMPROOT$3\" ;; esac\n"
                     "exec /bin/ln \"$@\"\n");
    osr_sb_stub_body(&sb, "tee",
                     "case \"$1\" in /usr/local/share/applications/*) "
                     "exec /usr/bin/tee \"$TMPROOT$1\" ;; esac\n"
                     "exec /usr/bin/tee \"$@\"\n");
    osr_sb_stub_body(
        &sb, "curl",
        "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
        "_dest=; _prev=\n"
        "for _a in \"$@\"; do [ \"$_prev\" = \"-o\" ] && _dest=$_a; _prev=$_a; done\n"
        "if [ -z \"$_dest\" ]; then\n"
        "  printf '{\"tag_name\": \"%s\"}\\n' \"$ZENVER\"; exit 0\n"
        "fi\n"
        "_stage=$TMPROOT/fake-zen; rm -rf \"$_stage\"; /bin/mkdir -p \"$_stage/zen\"\n"
        "printf '#!/bin/sh\\n' >\"$_stage/zen/zen\"; chmod +x \"$_stage/zen/zen\"\n"
        "printf '[App]\\nVersion=%s\\n' \"$ZENVER\" >\"$_stage/zen/application.ini\"\n"
        "tar -cJf \"$_dest\" -C \"$_stage\" zen\n");

    run_module("zen-browser");
    ran("zen-browser/desktop/releases/download/1.26b/zen.linux-x86_64.tar.xz",
        "zen: Debian and Ubuntu take the newest release tarball, with no "
        "flatpak");
    said("installing Zen Browser 1.26b",
         "zen: and the version being installed is named");
    holds("opt/zen/application.ini", "Version=1.26b",
          "zen: the tree lands in its prefix");
    ran("chown -R tester ROOT/opt/zen",
        "zen: owned by the user, because the browser updates itself in place");
    holds("usr/local/share/applications/zen.desktop", "/opt/zen/zen %u",
          "zen: the menu entry starts the tarball's binary");
    osr_assert_true(access(at("usr/local/bin/zen-browser"), X_OK) == 0,
                    "zen: and zen-browser on PATH resolves to it");

    build("provide_zen_browser");
    did_not("curl -fsSL -o",
            "zen: a tree at the newest release downloads nothing (§2)");
    said("Zen Browser 1.26b already installed", "zen: and says so");

    osr_sb_env(&sb, "ZENVER", "1.27b");
    build("provide_zen_browser");
    said("upgrading Zen Browser 1.26b -> 1.27b",
         "zen: a newer release upgrades the tree, naming both versions");
    holds("opt/zen/application.ini", "Version=1.27b",
          "zen: and the new tree replaces the old one");

    osr_sb_rm(&sb, "bin/thunderbird");
    osr_sb_rm(&sb, "bin/snap");
    osr_sb_rm(&sb, "bin/chown");
    osr_sb_real(&sb, "mkdir");
    osr_sb_real(&sb, "ln");
    osr_sb_real(&sb, "tee");
    osr_sb_stub_body(&sb, "dpkg", "exit 1\n");
    osr_sb_env(&sb, "OSR_THEME", "");
    osr_sb_env(&sb, "OSR_THEME_DIR", "");

    /* ================================================================
     * 4. rust -- a toolchain that installs itself, as the user
     * ================================================================ */
    hs_path(&p, hs_text(&sb.osr_root), "../config");
    osr_sb_env(&sb, "OSR_DOTFILES", hs_text(&p));
    osr_sb_stub_body(&sb, "curl",
                     "printf 'curl %s\\n' \"$*\" >>\"$LOG\"\n"
                     "printf 'true\\n'\n");
    osr_sb_stub_body(
        &sb, "sh",
        "if [ \"$1\" = \"-s\" ]; then\n"
        "  printf 'sh -s %s\\n' \"$*\" >>\"$LOG\"; cat >/dev/null; exit 0\n"
        "fi\n"
        "exec /bin/sh \"$@\"\n");
    osr_sb_stub_body(
        &sb, "bash",
        "printf 'bash %s\\n' \"$*\" >>\"$LOG\"\ncat >/dev/null\nexit 0\n");
    osr_sb_rm(&sb, "home");
    osr_sb_mkdir(&sb, "home");
    run_module("rust");
    ran("sudo -u tester sh -s -- -y --default-toolchain stable",
        "rust: rustup is piped into a shell AS THE USER -- a toolchain "
        "installed as root lands in root's home and the user never sees it");
    ran("sudo -u tester bash",
        "rust: and cargo-binstall's own installer likewise");

    /* SS2: an existing toolchain is not reinstalled, it is updated. The
     * rustup stub moves rustc from 1.91.0 to 1.92.0 as a real update would. */
    osr_sb_write(&sb, "home/.cargo/bin/cargo", "#!/bin/sh\n", 0755);
    osr_sb_write(&sb, "home/.cargo/bin/rustc",
                 "#!/bin/sh\necho 'rustc 1.91.0 (aaaaaaaaa 2026-10-30)'\n",
                 0755);
    osr_sb_write(&sb, "home/.cargo/bin/rustup",
                 "#!/bin/sh\n"
                 "printf '#!/bin/sh\\necho \"rustc 1.92.0 (b 2026-12-11)\"\\n' "
                 ">\"$(dirname \"$0\")/rustc\"\n",
                 0755);
    run_module("rust");
    did_not("sh -s -- -y",
            "rust: an existing cargo means rustup is not run again (§2)");
    ran("rustup update stable",
        "rust: a rerun updates the stable toolchain instead");
    said("upgraded rust 1.91.0 -> 1.92.0",
         "rust: and says which version it moved from and to");

    run_module("rust");
    said("rust 1.92.0 is current",
         "rust: with nothing newer, it says the installed one is current");

    /* ================================================================
     * 5. mirrors -- the multi-minute probe that must run once
     * ================================================================ */
    osr_sb_env_arch(&sb);
    osr_sb_env(&sb, "OSR_MIRRORS_N", "2");
    osr_sb_env(&sb, "OSR_PACMAN_DIR", at("etc/pacman.d"));
    osr_sb_write(&sb, "etc/pacman.d/mirrorlist",
                 "Server = https://one.example/$repo/os/$arch\n"
                 "Server = https://two.example/$repo/os/$arch\n"
                 "Server = https://three.example/$repo/os/$arch\n",
                 0644);
    osr_sb_stub_body(&sb, "pacman",
                     "case \"$1\" in -Q*) exit 1 ;; esac\n"
                     "printf 'pacman %s\\n' \"$*\" >>\"$LOG\"\nexit 0\n");
    /* rankmirrors is the multi-minute part; it echoes back what it was fed. */
    osr_sb_stub_body(
        &sb, "rankmirrors",
        "printf 'rankmirrors %s\\n' \"$*\" >>\"$LOG\"\n"
        "for _a in \"$@\"; do _last=$_a; done\n"
        "printf '# ranked from: %s\\n' \"$_last\"\n"
        "grep '^Server' \"$_last\" 2>/dev/null | head -n \"${OSR_MIRRORS_N:-16}\"\n");

    run_module("mirrors");
    ran("pacman-contrib",
        "mirrors: the ranker itself is installed first -- rankmirrors is not "
        "in the base system");
    holds("etc/pacman.d/mirrorlist.backup", "three.example",
          "mirrors: the pristine list is backed up before it is replaced, with "
          "every mirror still in it");
    lacks("etc/pacman.d/mirrorlist", "three.example",
          "mirrors: and the live list is trimmed to the requested count");
    ran("pacman -Sy",
        "mirrors: the index is refreshed after the swap, because every mirror "
        "the box knew about has just changed");

    run_module("mirrors");
    said("already ranked",
         "mirrors: a second run skips the probe (§2) -- it takes minutes, and "
         "a rice install that redid it every time would be unusable");
    did_not("rankmirrors", "mirrors: and nothing is measured again");

    osr_sb_env(&sb, "OSR_MIRRORS_FORCE", "1");
    run_module("mirrors");
    ran("rankmirrors",
        "mirrors: OSR_MIRRORS_FORCE=1 re-ranks -- mirror quality ages, so "
        "there has to be a way to redo it without deleting a stamp file");
    osr_sb_env(&sb, "OSR_MIRRORS_FORCE", "");

    hs_free(&p);
    osr_sb_free(&sb);
    return osr_finish();
}
