/* lib/build_opt.c -- builders that install a vendor's release tarball as a
 * whole tree under /opt: Thunderbird, DataGrip, Telegram, Zen, Yandex Browser
 * on Void and SQL Developer. Each stages beside its prefix
 * (bld_opt_install_tree) and swaps the tree in.
 *
 * A builder is static and reached through bld_opt, the table at the bottom,
 * which lib/build.c searches.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "buildkit.h"
#include "fetch.h"
#include "module.h"

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- Thunderbird (Mozilla release tarball) -------------------------------- */

const char *osr_thunderbird_prefix(void) {
    return env_str("OSR_THUNDERBIRD_PREFIX", "/opt/thunderbird");
}

/* ini_version -- the Version= of a Mozilla tree's application.ini (Firefox,
 * Thunderbird, Zen), 0 when the tree has none. */
static int ini_version(Str *out, const char *dir) {
    Str path;
    char *ini;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    str_init(&path);
    str_setz(&path, dir, "/application.ini", (const char *)NULL);
    ini = slurp(str_text(&path), &len);
    str_free(&path);
    if (ini == NULL) return 0;
    while (!found && next_line(ini, len, &pos, &line)) {
        if (line.len > 8 && memcmp(line.start, "Version=", 8) == 0) {
            str_reset(out);
            str_add(out, line.start + 8, line.len - 8);
            found = 1;
        }
    }
    free(ini);
    return found;
}

/* thunderbird_version_at -- the version of the Thunderbird tree in dir, 0 when
 * there is no runnable one. */
static int thunderbird_version_at(Str *out, const char *dir) {
    Str exe;
    int ok;

    str_init(&exe);
    str_setz(&exe, dir, "/thunderbird", (const char *)NULL);
    ok = access(str_text(&exe), X_OK) == 0 && ini_version(out, dir);
    str_free(&exe);
    return ok;
}

/* thunderbird_has_version -- is the tree in dir that exact release? */
static int thunderbird_has_version(const char *dir, const Str *version) {
    Str have;
    int same;

    str_init(&have);
    same = thunderbird_version_at(&have, dir)
           && strcmp(str_text(&have), str_text(version)) == 0;
    str_free(&have);
    return same;
}

/* thunderbird_launchers -- /usr/local/bin/thunderbird and a menu entry, both
 * pointing into the prefix. 0 when either cannot be written. */
static int thunderbird_launchers(void) {
    const char *prefix = osr_thunderbird_prefix();
    Str binary, entry;
    char *argv[5];
    int ok;

    str_initv(&binary, &entry, (Str *)NULL);
    str_setz(&binary, prefix, "/thunderbird", (const char *)NULL);
    str_setz(
        &entry,
        "[Desktop Entry]\nName=Thunderbird\nComment=Send and receive mail\nExec=",
        binary.p, " %u\nIcon=", prefix,
        "/chrome/icons/default/default128.png\n"
        "Terminal=false\nType=Application\nCategories=Network;Email;\n"
        "MimeType=x-scheme-handler/mailto;message/rfc822;\n"
        "StartupNotify=true\nStartupWMClass=thunderbird\n",
        (const char *)NULL);

    argv[0] = (char *)"mkdir";
    argv[1] = (char *)"-p";
    argv[2] = (char *)"/usr/local/bin";
    argv[3] = (char *)LOCAL_APPS_DIR;
    argv[4] = NULL;
    ok = osr_run_root(argv) == 0;
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sfnT";
    argv[2] = binary.p;
    argv[3] = (char *)"/usr/local/bin/thunderbird";
    ok = ok && osr_run_root(argv) == 0
         && osr_write_root(LOCAL_APPS_DIR "/thunderbird.desktop",
                           str_text(&entry));
    if (ok) bld_refresh_desktop_db(LOCAL_APPS_DIR);
    str_freev(&binary, &entry, (Str *)NULL);
    return ok;
}

/* thunderbird_publish -- swap the staged tree src in as prefix, as root
 * under a lock on parent; 1 on success. The lock serializes replacements and
 * the .osr-old backup lets a retry recover a swap interrupted between the
 * renames. */
static int thunderbird_publish(const char *parent, const char *src,
                               const char *prefix) {
    static const char publish[] =
        "set -e\n"
        "old=$2.osr-old\n"
        "if [ -e \"$old\" ] || [ -L \"$old\" ]; then\n"
        "    if [ ! -e \"$2\" ] && [ ! -L \"$2\" ]; then mv -T -- \"$old\" \"$2\"; fi\n"
        "fi\n"
        "chown -hR 0:0 -- \"$1\"\n"
        "rm -rf -- \"$old\"\n"
        "if [ -e \"$2\" ] || [ -L \"$2\" ]; then mv -T -- \"$2\" \"$old\"; fi\n"
        "if ! mv -T -- \"$1\" \"$2\"; then\n"
        "    if [ -e \"$old\" ] || [ -L \"$old\" ]; then mv -T -- \"$old\" \"$2\"; fi\n"
        "    exit 1\n"
        "fi\n"
        "rm -rf -- \"$old\"";
    char *argv[9];

    argv[0] = (char *)"flock";
    argv[1] = (char *)parent;
    argv[2] = (char *)"sh";
    argv[3] = (char *)"-c";
    argv[4] = (char *)publish;
    argv[5] = (char *)"thunderbird-publish";
    argv[6] = (char *)src;
    argv[7] = (char *)prefix;
    argv[8] = NULL;
    return osr_run_root(argv) == 0;
}

/* thunderbird_replace_archive -- move the patched output over archive as
 * root, only if archive is still the file original describes: a concurrent
 * upgrade can replace omni.ja while the patch is built. 1 on success. */
static int thunderbird_replace_archive(const char *parent, const char *output,
                                       const char *archive,
                                       const struct stat *original) {
    static const char replace[] =
        "set -e\n"
        "[ \"$(stat -Lc '%d:%i' -- \"$2\")\" = \"$3\" ]\n"
        "chown 0:0 -- \"$1\"\n"
        "mv -fT -- \"$1\" \"$2\"";
    char identity[64];
    char *argv[10];

    sprintf(identity, "%lu:%lu", (unsigned long)original->st_dev,
            (unsigned long)original->st_ino);
    argv[0] = (char *)"flock";
    argv[1] = (char *)parent;
    argv[2] = (char *)"sh";
    argv[3] = (char *)"-c";
    argv[4] = (char *)replace;
    argv[5] = (char *)"thunderbird-replace-archive";
    argv[6] = (char *)output;
    argv[7] = (char *)archive;
    argv[8] = identity;
    argv[9] = NULL;
    return osr_run_root(argv) == 0;
}

/* thunderbird_patch_photos -- apply the LDAP photo patch to tree's omni.ja,
 * built in staging; parent non-NULL means tree is live and the swap is
 * locked. Only warns on failure: a release whose LDAP code changed still
 * gets its security update. The patcher writes nothing on a no-op. */
static void thunderbird_patch_photos(const char *tree, const char *staging,
                                     const char *parent) {
    Str script, archive, output;
    struct stat original;
    char *argv[5];
    int ok;

    str_initv(&script, &archive, &output, (Str *)NULL);
    str_setz(&script, osr_mod_root(), "/modules/src/thunderbird-ldap-photos.py",
             (const char *)NULL);
    str_setz(&archive, tree, "/omni.ja", (const char *)NULL);
    str_setz(&output, staging, "/omni.ja", (const char *)NULL);
    argv[0] = (char *)"python3";
    argv[1] = script.p;
    argv[2] = archive.p;
    argv[3] = output.p;
    argv[4] = NULL;
    ok = stat(archive.p, &original) == 0 && osr_have_cmd("python3")
         && osr_run(argv) == 0;
    if (ok && file_exists(output.p)) {
        ok = parent != NULL ? thunderbird_replace_archive(parent, output.p,
                                                          archive.p, &original)
                            : rename(output.p, archive.p) == 0;
        if (ok) osr_info("applied the Thunderbird LDAP photo patch");
    }
    if (!ok) osr_warn("could not apply the Thunderbird LDAP photo patch");
    str_freev(&script, &archive, &output, (Str *)NULL);
}

/* provide_thunderbird_tarball -- install or upgrade Thunderbird from
 * Mozilla's newest release tarball, compared with the tree's
 * application.ini, and patch its LDAP photo code. */
static int provide_thunderbird_tarball(void) {
    /* Over 40 lines: resolve and check the URL, then patch or install. */
    static const char latest[] =
        "https://download.mozilla.org/?product=thunderbird-latest&os=linux64&lang=en-US";
    const char *prefix = osr_thunderbird_prefix();
    Str url, file, version, have, tmp, tar_path, src;
    char parent[OSR_PATH_MAX];
    int ok = 0;

    if (strcmp(bld_arch(), "x86_64") != 0)
        osr_die(
            "the official Thunderbird release tarball requires Linux x86_64");

    str_initv(&url, &file, &version, &have, &tmp, &tar_path, &src, (Str *)NULL);
    if (!osr_fetch_final_url(&url, latest))
        osr_die("could not resolve Mozilla's current Thunderbird release");
    base_of(&file, str_text(&url));
    if (strncmp(str_text(&url), "https://", 8) != 0 || file.len <= 12 + 7
        || strncmp(str_text(&file), "thunderbird-", 12) != 0
        || !ends_with(str_text(&file), ".tar.xz"))
        osr_die("unexpected Thunderbird download URL: %s", str_text(&url));
    str_add(&version, file.p + 12, file.len - 12 - 7);

    osr_dirname(prefix, parent, sizeof(parent));
    if (thunderbird_has_version(prefix, &version)) {
        osr_info_installed("Thunderbird", version.p);
        if (bld_stage_dir(&tmp, parent, "thunderbird")) {
            thunderbird_patch_photos(prefix, tmp.p, parent);
            bld_rm_rf_root(tmp.p);
        } else {
            osr_warn("could not stage the Thunderbird LDAP photo patch");
        }
    } else {
        if (!bld_stage_dir(&tmp, parent, "thunderbird"))
            osr_die("failed to create a Thunderbird staging directory under %s",
                    parent);
        str_setz(&tar_path, tmp.p, "/", file.p, (const char *)NULL);
        str_setz(&src, tmp.p, "/thunderbird", (const char *)NULL);
        if (thunderbird_version_at(&have, prefix))
            osr_infof("upgrading Thunderbird %s -> %s", have.p, version.p);
        else
            osr_infof("installing Thunderbird %s", version.p);
        ok = osr_fetch_download(url.p, tar_path.p, 0)
             && bld_unpack(tar_path.p, tmp.p)
             && thunderbird_has_version(src.p, &version);
        if (ok) {
            thunderbird_patch_photos(src.p, tmp.p, NULL);
            ok = thunderbird_publish(parent, src.p, prefix);
        }
        bld_rm_rf_root(tmp.p);
        if (!ok)
            osr_die("failed to install Thunderbird %s into %s", version.p,
                    prefix);
    }
    ok = thunderbird_launchers();
    str_freev(&url, &file, &version, &have, &tmp, &tar_path, &src, (Str *)NULL);
    if (!ok) osr_die("failed to install the Thunderbird launchers");
    return 1;
}

/* --- DataGrip (JetBrains tarball) ----------------------------------------
 * JetBrains ships DataGrip for Linux as a tarball only, a self-contained tree
 * with its own JBR, so unpacking it under /opt is the supported install.
 * OSR_DATAGRIP_PREFIX is the one tree this builder owns; any other copy
 * (Toolbox, snap, flatpak, a distro package, a hand-unpacked tree) is
 * reported and left alone (§5). */
#define DATAGRIP_PREFIX "/opt/datagrip"
#define DATAGRIP_FEED \
    "https://data.services.jetbrains.com/products/releases?code=DG&latest=true&type=release"

/* datagrip_prefix -- $OSR_DATAGRIP_PREFIX, else DATAGRIP_PREFIX: a test
 * points the install at a sandbox. */
static const char *datagrip_prefix(void) {
    return env_str("OSR_DATAGRIP_PREFIX", DATAGRIP_PREFIX);
}

/* dg_path -- <prefix><suffix>, in one shared buffer that the next call
 * overwrites. */
static const char *dg_path(const char *suffix) {
    static Str held;
    static int ready = 0;
    if (!ready) {
        str_init(&held);
        ready = 1;
    }
    str_setz(&held, datagrip_prefix(), suffix, (const char *)NULL);
    return str_text(&held);
}

/* datagrip_latest -- version, url and size (0 when the feed omits it) of
 * this arch's Linux tarball, from JetBrains' releases feed. The arch key is
 * matched with its `":{"link":"` tail, so "linux" never matches
 * "linuxARM64". Dies when the feed yields no usable tarball. */
static void datagrip_latest(Str *ver, Str *url, long *size) {
    /* Over 40 lines: pick the key, scan the feed, validate the result. */
    const char *key;
    Str feed, pat;
    const char *p;

    if (strcmp(bld_arch(), "x86_64") == 0)
        key = "linux";
    else if (strcmp(bld_arch(), "aarch64") == 0)
        key = "linuxARM64";
    else {
        osr_die(
            "JetBrains publishes no Linux %s DataGrip build (x86_64/aarch64 only)",
            bld_arch());
        return;
    }

    str_init(&feed);
    if (!osr_fetch_buffer(&feed, DATAGRIP_FEED))
        osr_die("failed to query the JetBrains releases feed for DataGrip");

    str_reset(ver);
    (void)osr_json_string_field(ver, str_text(&feed), "version");

    str_init(&pat);
    str_addzz(&pat, "\"", key, "\":{\"link\":\"", (const char *)NULL);
    str_reset(url);
    *size = 0;
    p = strstr(str_text(&feed), str_text(&pat));
    if (p != NULL) {
        p += pat.len;
        while (*p != '\0' && *p != '"') str_addc(url, *p++);
        if (strncmp(p, "\",\"size\":", 9) == 0) {
            p += 9;
            *size = atol(p);
        }
    }
    str_freev(&pat, &feed, (Str *)NULL);

    if (strncmp(str_text(url), "https://", 8) != 0
        || !ends_with(str_text(url), ".tar.gz"))
        osr_die(
            "could not resolve the DataGrip %s tarball from the JetBrains feed",
            key);
    if (ver->len == 0)
        osr_die(
            "could not resolve the DataGrip version from the JetBrains feed");
}

/* datagrip_version_at -- the version of an unpacked DataGrip tree.
 * product-info.json sits at the root of every JetBrains IDE tarball. */
static int datagrip_version_at(Str *out, const char *dir) {
    Str path;
    char *text;
    size_t len;
    int ok = 0;

    str_init(&path);
    str_addzz(&path, dir, "/product-info.json", (const char *)NULL);
    text = slurp(str_text(&path), &len);
    str_free(&path);
    if (text == NULL) return 0;
    str_reset(out);
    ok = osr_json_string_field(out, text, "version") && out->len > 0;
    free(text);
    return ok;
}

/* warn_glob -- osr_warnf(fmt, path) once per directory <dir>/<prefix>*
 * other than skip (NULL: none), the prefix compared case-insensitively
 * (`[Dd]ata[Gg]rip*`). */
static void warn_glob(const char *dir, const char *prefix, const char *skip,
                      const char *fmt) {
    DIR *d = opendir(dir);
    struct dirent *e;
    size_t n = strlen(prefix);

    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        Str path;
        struct stat st;

        if (strncasecmp(e->d_name, prefix, n) != 0) continue;
        str_init(&path);
        str_addzz(&path, dir, "/", e->d_name, (const char *)NULL);
        if (stat(str_text(&path), &st) == 0 && S_ISDIR(st.st_mode)
            && (skip == NULL || strcmp(str_text(&path), skip) != 0)) {
            osr_warnf(fmt, str_text(&path));
        }
        str_free(&path);
    }
    closedir(d);
}

/* have_pkg_ui -- `command -v <tool> && <tool> <args...>` quietly: the shape
 * both "is there a snap/flatpak of this" probes use. */
static int have_pkg_ui(const char *tool, const char *a1, const char *a2) {
    char *argv[4];
    if (!osr_have_cmd(tool)) return 0;
    argv[0] = (char *)tool;
    argv[1] = (char *)a1;
    argv[2] = (char *)a2;
    argv[3] = NULL;
    return osr_run_quiet(argv) == 0;
}

/* datagrip_report_foreign -- warn about each DataGrip copy this builder does
 * not own: one earlier on PATH is the one that opens, so a silent "upgraded"
 * here would upgrade a tree nobody runs. Reported, never removed (§5). */
static void datagrip_report_foreign(void) {
    Str toolbox;

    if (have_pkg_ui("snap", "list", "datagrip"))
        osr_warn(
            "a DataGrip snap is installed - it is separate from " DATAGRIP_PREFIX
            " and is not upgraded here");
    if (have_pkg_ui("flatpak", "info", "com.jetbrains.DataGrip"))
        osr_warn(
            "the com.jetbrains.DataGrip flatpak is installed - separate from " DATAGRIP_PREFIX
            ", not upgraded here");
    if (osr_pkg_native_installed("datagrip"))
        osr_warn(
            "a native 'datagrip' package is installed - separate from " DATAGRIP_PREFIX
            ", not upgraded here");

    str_init(&toolbox);
    str_addzz(&toolbox, osr_mod_home(), "/.local/share/JetBrains/Toolbox/apps",
              (const char *)NULL);
    warn_glob(
        str_text(&toolbox), "datagrip", NULL,
        "JetBrains Toolbox has its own DataGrip at %s - Toolbox updates that one, "
        "this module updates " DATAGRIP_PREFIX);
    str_free(&toolbox);
    warn_glob("/opt", "datagrip", datagrip_prefix(),
              "an unpacked DataGrip tree at %s is not owned by this module - "
              "remove it if it is a leftover");
}

/* datagrip_desktop_entry -- the launcher symlink and a menu entry for the
 * installed tree, which ships no .desktop; the icon comes from the tree.
 * Rerun-safe, so it also repairs a lost entry. Dies with no launcher. */
static void datagrip_desktop_entry(void) {
    Str exe, icon, entry;

    str_init(&exe);
    str_addz(&exe, dg_path("/bin/datagrip"));
    if (access(str_text(&exe), X_OK) != 0) {
        str_reset(&exe);
        str_addz(&exe, dg_path("/bin/datagrip.sh"));
    }
    if (access(str_text(&exe), X_OK) != 0)
        osr_die("no DataGrip launcher under %s/bin", datagrip_prefix());

    bld_link_bin(exe.p, "datagrip");

    str_init(&icon);
    if (file_exists(dg_path("/bin/datagrip.png")))
        str_addz(&icon, dg_path("/bin/datagrip.png"));
    else if (file_exists(dg_path("/bin/datagrip.svg")))
        str_addz(&icon, dg_path("/bin/datagrip.svg"));
    else
        osr_warn(
            "no datagrip icon in the tarball - the menu entry will use the theme fallback");

    /* StartupWMClass is what the IDE actually sets on its window; without it
     * the taskbar shows a second, unnamed entry. */
    str_init(&entry);
    str_addzz(&entry,
              "[Desktop Entry]\nName=DataGrip\nComment=Database IDE\nExec=",
              str_text(&exe),
              " %f\nIcon=", icon.len > 0 ? str_text(&icon) : "datagrip",
              (const char *)NULL);
    str_addz(&entry, "\nTerminal=false\nType=Application\n"
                     "Categories=Development;IDE;Database;\n"
                     "Keywords=sql;database;jetbrains;\n"
                     "StartupNotify=true\nStartupWMClass=jetbrains-datagrip\n");
    (void)osr_write_root("/usr/share/applications/datagrip.desktop",
                         str_text(&entry));
    bld_refresh_desktop_db("/usr/share/applications");

    str_freev(&exe, &icon, &entry, (Str *)NULL);
}

/* provide_datagrip -- install or upgrade DataGrip from the vendor tarball,
 * comparing the tree's product-info.json with the feed (§2). The tree is
 * root-owned, so the IDE's own updater cannot patch it: this builder is the
 * update path. */
static int provide_datagrip(void) {
    Str ver, url, have, base;
    long size = 0;

    str_initv(&ver, &url, (Str *)NULL);
    datagrip_latest(&ver, &url, &size);
    datagrip_report_foreign();

    str_init(&have);
    if (datagrip_version_at(&have, datagrip_prefix())
        && strcmp(str_text(&have), str_text(&ver)) == 0) {
        osr_info_installed("DataGrip", str_text(&ver));
        datagrip_desktop_entry();
        str_freev(&ver, &url, &have, (Str *)NULL);
        return 1;
    }
    if (have.len > 0)
        osr_infof("upgrading DataGrip %s -> %s", str_text(&have),
                  str_text(&ver));
    else
        osr_infof("installing DataGrip %s", str_text(&ver));
    str_free(&have);

    str_init(&base);
    base_of(&base, str_text(&url));
    osr_infof("downloading %s (%ld MiB)", str_text(&base), size / 1048576);
    bld_opt_install_tree(datagrip_prefix(), str_text(&url), size,
                         "product-info.json", "datagrip");
    (void)osr_chown_r("0:0", datagrip_prefix());
    datagrip_desktop_entry();
    str_freev(&ver, &url, &base, (Str *)NULL);
    return 1;
}

/* --- Telegram Desktop (vendor tarball) -----------------------------------
 * The download link redirects to the current tsetup.<version>.tar.xz, a
 * self-contained Telegram/ tree. Distro packages lag, and a messenger whose
 * protocol moves is worth taking from upstream. The tree is the riced user's
 * so Telegram's own updater works, and Telegram writes its own .desktop entry
 * on first run. */
#define TELEGRAM_PREFIX "/opt/telegram-desktop"

/* telegram_latest -- version, url and size (0 when unknown) of the current
 * release, from the redirect the download link answers with. Dies when it
 * does not resolve to a tsetup tarball. */
static void telegram_latest(Str *ver, Str *url, long *size) {
    const char *link =
        env_str("OSR_TELEGRAM_URL", "https://telegram.org/dl/desktop/linux");
    Str file;
    const char *p;

    if (strcmp(bld_arch(), "x86_64") != 0)
        osr_die("Telegram publishes no Linux %s desktop tarball (x86_64 only)",
                bld_arch());
    str_reset(url);
    if (!osr_fetch_final_url(url, link) || !ends_with(str_text(url), ".tar.xz")
        || strstr(str_text(url), "tsetup.") == NULL)
        osr_die("could not resolve the Telegram tarball from %s", link);

    str_init(&file);
    base_of(&file, str_text(url)); /* tsetup.5.9.0.tar.xz */
    p = str_text(&file);
    if (strncmp(p, "tsetup.", 7) == 0) p += 7;
    str_reset(ver);
    str_add(ver, p, strlen(p) - 7); /* drop ".tar.xz" */
    str_free(&file);
    *size = osr_fetch_remote_size(str_text(url));
    if (*size < 0) *size = 0;
}

/* telegram_report_foreign -- warn about each Telegram copy this builder does
 * not own: one earlier on PATH is the one that opens, and each keeps its own
 * tdata, so the wrong one looks like lost chats. Reported, never removed
 * (§5). */
static void telegram_report_foreign(void) {
    if (have_pkg_ui("snap", "list", "telegram-desktop"))
        osr_warn(
            "a telegram-desktop snap is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
    if (have_pkg_ui("flatpak", "info", "org.telegram.desktop"))
        osr_warn(
            "the org.telegram.desktop flatpak is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
    if (osr_pkg_native_installed("telegram-desktop"))
        osr_warn(
            "a native 'telegram-desktop' package is installed - separate from " TELEGRAM_PREFIX
            ", not updated here");
}

/* provide_telegram -- install or update Telegram Desktop from the vendor
 * tarball. The installed version is a stamp this builder writes, since the
 * binary has no --version; after Telegram updates itself the stamp is stale
 * and a rerun reinstalls once. */
static int provide_telegram(void) {
    const char *prefix = env_str("OSR_TELEGRAM_PREFIX", TELEGRAM_PREFIX);
    Str ver, url, stamp, binary, have;
    long size = 0;

    str_initv(&ver, &url, &stamp, &binary, &have, (Str *)NULL);
    telegram_latest(&ver, &url, &size);
    telegram_report_foreign();

    str_addzz(&stamp, prefix, "/.osr-version", (const char *)NULL);
    str_addzz(&binary, prefix, "/Telegram", (const char *)NULL);
    if (access(str_text(&binary), X_OK) == 0) bld_read_stamp(&have, stamp.p);
    if (bld_version_plan("Telegram Desktop", str_text(&have), str_text(&ver))) {
        bld_opt_install_tree(prefix, str_text(&url), size, "Telegram",
                             "telegram");
        str_addc(&ver, '\n');
        (void)osr_write_root(stamp.p, str_text(&ver));
        (void)osr_chown_r(osr_mod_user(), prefix);
    }
    bld_link_bin(binary.p, "telegram-desktop");

    str_freev(&ver, &url, &stamp, &binary, &have, (Str *)NULL);
    return 1;
}

/* --- Zen Browser (vendor tarball) -----------------------------------------
 * Zen publishes no apt repo, only a Flathub app, an AppImage and a release
 * tarball. The tarball carries Mozilla's updater, so the tree is the riced
 * user's, as Mozilla documents a tarball install. The profile (~/.zen) is
 * never touched. */
#define ZEN_PREFIX "/opt/zen"

/* zen_launchers -- `zen-browser` on PATH and the menu entry the tarball does
 * not ship, both pointing into prefix. */
static void zen_launchers(const char *prefix) {
    Str exe, entry;

    str_initv(&exe, &entry, (Str *)NULL);
    str_setz(&exe, prefix, "/zen", (const char *)NULL);
    bld_link_bin(exe.p, "zen-browser");
    str_setz(&entry,
             "[Desktop Entry]\nName=Zen Browser\nComment=Web browser\n"
             "Keywords=web;browser;internet;\nExec=",
             exe.p, " %u\nIcon=", prefix,
             "/browser/chrome/icons/default/default128.png\n"
             "Terminal=false\nType=Application\nStartupNotify=true\n"
             "StartupWMClass=zen\nCategories=Network;WebBrowser;\n"
             "MimeType=text/html;application/xhtml+xml;"
             "x-scheme-handler/http;x-scheme-handler/https;\n"
             "Actions=new-window;new-private-window;\n\n"
             "[Desktop Action new-window]\nName=New Window\nExec=",
             exe.p,
             " --new-window %u\n\n"
             "[Desktop Action new-private-window]\nName=New Private Window\n"
             "Exec=",
             exe.p, " --private-window %u\n", (const char *)NULL);
    (void)osr_mkdir_p_root(LOCAL_APPS_DIR);
    if (!osr_write_root(LOCAL_APPS_DIR "/zen.desktop", str_text(&entry)))
        osr_warn("failed to write the Zen Browser menu entry");
    bld_refresh_desktop_db(LOCAL_APPS_DIR);
    str_freev(&exe, &entry, (Str *)NULL);
}

/* provide_zen_browser -- install or upgrade Zen Browser from the newest
 * release tarball, compared with the version in the tree's application.ini. A
 * failed lookup keeps an installed tree. */
static int provide_zen_browser(void) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    const char *prefix = env_str("OSR_ZEN_PREFIX", ZEN_PREFIX);
    const char *a = bld_arch_map(names, "Zen Browser");
    Str tag, have, asset, url;

    str_initv(&tag, &have, &asset, &url, (Str *)NULL);
    (void)ini_version(&have, prefix);
    if (!osr_github_latest_quiet(&tag, "zen-browser/desktop")) {
        if (have.len == 0)
            osr_die("failed to resolve the latest Zen Browser release");
        osr_warnf("could not look up the latest Zen Browser - keeping %s",
                  str_text(&have));
    } else if (bld_version_plan("Zen Browser", str_text(&have),
                                str_text(&tag))) {
        str_setz(&asset, "zen.linux-", a, ".tar.xz", (const char *)NULL);
        bld_gh_asset(&url, "zen-browser/desktop", &tag, str_text(&asset));
        bld_opt_install_tree(prefix, str_text(&url), 0, "zen", "zen");
        (void)osr_chown_r(osr_mod_user(), prefix);
    }
    zen_launchers(prefix);

    str_freev(&tag, &have, &asset, &url, (Str *)NULL);
    return 1;
}

/* --- Yandex Browser and Chrome on Void (unpacked .deb) -------------------
 * The vendors publish a deb and an rpm only, and Void has no binary package,
 * so the official .deb is unpacked: a self-contained Chromium tree under /opt
 * plus the launcher and .desktop entries from ./usr.
 * lib/archive.c reads both the `ar` container and the data tarball. ./etc is
 * left behind: it holds a daily cron job for apt and, in Yandex's, a "make me
 * your default browser" autostart entry. */

/* DebBrowser -- one of them: its title, the package and the apt repository it
 * is in, its tree, the program and setuid sandbox helper in that tree, the
 * launcher there and the command it becomes, and the logical name of what the
 * deb depends on. */
typedef struct {
    const char *title;
    const char *package;
    const char *repo;
    const char *dir;
    const char *program;
    const char *sandbox;
    const char *launcher;
    const char *command;
    const char *deps;
} DebBrowser;

/* deb_newest -- the URL of b's current .deb into out and its version into ver,
 * from the vendor repo's Packages index. Dies when the index names none. */
static void deb_newest(Str *out, Str *ver, const DebBrowser *b) {
    /* Over 40 lines: fetch the index, then parse one stanza. */
    Str index, stanza;
    size_t pos = 0;
    Line l;
    int in_stanza = 0, found = 0;

    str_initv(&index, &stanza, (Str *)NULL);
    str_setz(&stanza, "Package: ", b->package, (const char *)NULL);
    {
        Str feed;
        str_init(&feed);
        str_addzz(&feed, b->repo, "/dists/stable/main/binary-amd64/Packages",
                  (const char *)NULL);
        (void)osr_fetch_buffer(&index, str_text(&feed));
        str_free(&feed);
    }
    str_reset(out);
    while (!found && next_line(str_text(&index), index.len, &pos, &l)) {
        Str line;
        str_init(&line);
        str_add(&line, l.start, l.len);
        if (strcmp(str_text(&line), str_text(&stanza)) == 0) {
            in_stanza = 1;
        } else if (in_stanza && strncmp(str_text(&line), "Version:", 8) == 0) {
            const char *p = str_text(&line) + 8;
            while (is_space(*p)) p++;
            str_reset(ver);
            str_addz(ver, p);
        } else if (in_stanza && strncmp(str_text(&line), "Filename:", 9) == 0) {
            const char *p = str_text(&line) + 9;
            while (is_space(*p)) p++;
            str_addzz(out, b->repo, "/", (const char *)NULL);
            while (*p != '\0' && !is_space(*p)) str_addc(out, *p++);
            found = 1;
        }
        str_free(&line);
    }
    str_freev(&index, &stanza, (Str *)NULL);
    if (!found)
        osr_die("could not resolve the %s .deb from the vendor index",
                b->package);
}

/* deb_unpack -- download the .deb at url and unpack its files into <tmp>/root,
 * tmp being a new temporary directory. Dies, removing it, unless program (an
 * absolute path) is among them. */
static void deb_unpack(Str *tmp, const char *url, const char *program,
                       const char *what) {
    Str deb, names, data, root;
    size_t pos = 0;
    Line l;
    int ok;

    if (!bld_make_tmp_dir(tmp))
        osr_die("failed to create a temporary directory");
    str_initv(&deb, &names, &data, &root, (Str *)NULL);
    str_setz(&deb, tmp->p, "/app.deb", (const char *)NULL);
    if (!osr_fetch_download(url, deb.p, 0)) {
        bld_rm_rf(tmp->p);
        osr_die("failed to download %s", url);
    }

    /* The data tarball's compression varies, and its name with it. */
    ok = bld_unpack(deb.p, tmp->p);
    osr_list_dir(&names, tmp->p, NULL, NULL);
    while (data.len == 0 && next_line(str_text(&names), names.len, &pos, &l)) {
        if (l.len < 8 || memcmp(l.start, "data.tar", 8) != 0) continue;
        str_setz(&data, tmp->p, "/", (const char *)NULL);
        str_add(&data, l.start, l.len);
    }
    str_setz(&root, tmp->p, "/root", (const char *)NULL);
    (void)osr_mkdir_parents(root.p);
    ok = ok && data.len > 0 && bld_unpack(data.p, root.p);
    str_addz(&root, program);
    if (!ok || access(root.p, X_OK) != 0) {
        bld_rm_rf(tmp->p);
        osr_die("no %s in the %s .deb - its layout changed", program, what);
    }
    str_freev(&deb, &names, &data, &root, (Str *)NULL);
}

/* deb_place -- put what deb_unpack left in tmp into the system: dir (absolute)
 * replaced whole, its version recorded in dir/.osr-version, and ./usr laid
 * over /usr. Removes tmp. */
static void deb_place(const Str *tmp, const char *dir, const char *version) {
    Str from, parent, stamp, line;
    char *argv[5];
    int rc;

    str_initv(&from, &parent, &stamp, &line, (Str *)NULL);
    osr_dir_of(&parent, dir);
    (void)osr_mkdir_p_root(str_text(&parent));
    bld_rm_rf_root(dir);

    /* Not -a: it would hand the copies, and /usr itself, to the user who
     * unpacked them. */
    str_setz(&from, tmp->p, "/root", dir, (const char *)NULL);
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-RP";
    argv[2] = from.p;
    argv[3] = parent.p;
    argv[4] = NULL;
    rc = osr_run_root(argv);
    if (rc == 0) {
        str_setz(&stamp, dir, "/.osr-version", (const char *)NULL);
        str_setz(&line, version, "\n", (const char *)NULL);
        (void)osr_write_root(str_text(&stamp), str_text(&line));
        str_setz(&from, tmp->p, "/root/usr/.", (const char *)NULL);
        argv[2] = from.p;
        argv[3] = (char *)"/usr/";
        (void)osr_run_root(argv);
    }
    bld_rm_rf(tmp->p);
    str_freev(&from, &parent, &stamp, &line, (Str *)NULL);
    if (rc != 0) osr_die("failed to install %s", dir);
}

/* link_package_name -- /usr/bin/<package> -> launcher, which the menu entry
 * starts: the deb's own link is absolute, and lib/archive.c unpacks none. */
static void link_package_name(const char *package, const char *launcher) {
    char *argv[5];
    Str link;

    str_init(&link);
    str_setz(&link, "/usr/bin/", package, (const char *)NULL);
    argv[0] = (char *)"ln";
    argv[1] = (char *)"-sf";
    argv[2] = (char *)launcher;
    argv[3] = link.p;
    argv[4] = NULL;
    (void)osr_run_root(argv);
    str_free(&link);
}

/* install_deb_browser -- install or upgrade b from its unpacked .deb, against
 * the release recorded in its tree. */
static int install_deb_browser(const DebBrowser *b) {
    const char *deps[2];
    Str url, ver, have, tmp, path;

    if (strcmp(bld_arch(), "x86_64") != 0)
        osr_die("%s has no Linux %s build (amd64 only)", b->title, bld_arch());
    /* Unpacked, nothing resolves the deb's library dependencies: the map row
     * lists the same closure under one logical name. */
    deps[0] = b->deps;
    deps[1] = NULL;
    bld_pkg(deps);

    str_initv(&url, &ver, &have, &tmp, &path, (Str *)NULL);
    deb_newest(&url, &ver, b);
    str_setz(&path, b->dir, "/.osr-version", (const char *)NULL);
    bld_read_stamp(&have, str_text(&path));
    if (bld_version_plan(b->title, str_text(&have), str_text(&ver))) {
        str_setz(&path, b->dir, "/", b->program, (const char *)NULL);
        deb_unpack(&tmp, str_text(&url), str_text(&path), b->title);
        deb_place(&tmp, b->dir, str_text(&ver));

        /* dpkg restores the sandbox helper's setuid bit, which no unpacker
         * keeps, and Chromium will not start without it or user namespaces. */
        str_setz(&path, b->dir, "/", b->sandbox, (const char *)NULL);
        (void)osr_chmod("4755", str_text(&path), 1);
        str_setz(&path, b->dir, "/", b->launcher, (const char *)NULL);
        bld_link_bin(str_text(&path), b->command);
        link_package_name(b->package, str_text(&path));
        bld_refresh_desktop_db("/usr/share/applications");
    }
    str_freev(&url, &ver, &have, &tmp, &path, (Str *)NULL);
    return 1;
}

/* provide_yandex_browser_deb -- Yandex Browser, unpacked. */
static int provide_yandex_browser_deb(void) {
    static const DebBrowser yandex = {
        "Yandex Browser",
        "yandex-browser-stable",
        "https://repo.yandex.ru/yandex-browser/deb",
        "/opt/yandex/browser",
        "yandex_browser",
        "yandex_browser-sandbox",
        "yandex-browser",
        "yandex-browser",
        "yandex-browser-deps"
    };
    return install_deb_browser(&yandex);
}

/* provide_google_chrome_deb -- Google Chrome, unpacked. */
static int provide_google_chrome_deb(void) {
    static const DebBrowser chrome = {
        "Google Chrome",
        "google-chrome-stable",
        "https://dl.google.com/linux/chrome-stable/deb",
        "/opt/google/chrome",
        "chrome",
        "chrome-sandbox",
        "google-chrome",
        "google-chrome",
        "google-chrome-deps"
    };
    return install_deb_browser(&chrome);
}

/* --- Ladybird (vendor AppImage, unpacked) ---------------------------------
 * For the distros the project has no repository for. Unpacked, since running
 * an AppImage as it is needs FUSE 2 on the machine. The release manifest
 * carries the checksum. */
#define LADYBIRD_DIR      "/opt/ladybird"
#define LADYBIRD_RELEASES "https://download.ladybird.org/releases.json"

/* ladybird_newest -- the newest release's version, and its AppImage for arch:
 * the url and the sha256. Dies when the manifest names none. */
static void ladybird_newest(Str *ver, Str *url, Str *sha, const char *arch) {
    Str feed, name;
    const char *p;

    str_initv(&feed, &name, (Str *)NULL);
    (void)osr_fetch_buffer(&feed, LADYBIRD_RELEASES);
    /* Newest first, so the first match of each is that release's. */
    (void)osr_json_string_field(ver, str_text(&feed), "version");
    str_setz(&name, "ladybird-", str_text(ver), "-Linux-", arch, ".AppImage\"",
             (const char *)NULL);
    p = strstr(str_text(&feed), str_text(&name));
    if (p != NULL) {
        (void)osr_json_string_field(url, p, "url");
        (void)osr_json_string_field(sha, p, "sha256");
    }
    str_freev(&feed, &name, (Str *)NULL);
    if (ver->len == 0 || url->len == 0 || sha->len == 0)
        osr_die("could not resolve the Ladybird AppImage from its manifest");
}

/* ladybird_unpack -- download url and lay it out in a new temporary directory
 * tmp the way deb_place takes it. Dies, removing it, on any failure, a
 * checksum other than sha among them. */
static void ladybird_unpack(Str *tmp, const char *url, const char *sha) {
    /* The AppImage unpacks itself into ./squashfs-root. */
    static const char script[] =
        "set -e; cd \"$1\"; echo \"$2  app\" | sha256sum -c - >/dev/null; "
        "chmod +x app; ./app --appimage-extract >/dev/null; "
        "mkdir -p root/opt root/usr/share; "
        "mv squashfs-root/usr root/opt/ladybird; "
        "cp -R root/opt/ladybird/share/applications "
        "root/opt/ladybird/share/icons root/usr/share/";
    char *argv[7];
    Str app;

    if (!bld_make_tmp_dir(tmp))
        osr_die("failed to create a temporary directory");
    str_init(&app);
    str_setz(&app, tmp->p, "/app", (const char *)NULL);
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)script;
    argv[3] = (char *)"sh";
    argv[4] = tmp->p;
    argv[5] = (char *)sha;
    argv[6] = NULL;
    if (!osr_fetch_download(url, app.p, 0) || osr_run(argv) != 0) {
        bld_rm_rf(tmp->p);
        osr_die("failed to download, check or unpack %s", url);
    }
    str_free(&app);
}

/* provide_ladybird_appimage -- install or upgrade Ladybird from the unpacked
 * AppImage, against the release recorded in its tree. */
static int provide_ladybird_appimage(void) {
    static const char *const names[] = { "x86_64", "x86_64", "aarch64",
                                         "aarch64", NULL };
    static const char *const deps[] = { "ladybird-libs", NULL };
    const char *arch = bld_arch_map(names, "Ladybird");
    Str ver, url, sha, have, tmp;

    str_initv(&ver, &url, &sha, &have, &tmp, (Str *)NULL);
    ladybird_newest(&ver, &url, &sha, arch);
    bld_pkg(deps);
    bld_read_stamp(&have, LADYBIRD_DIR "/.osr-version");
    if (bld_version_plan("Ladybird", str_text(&have), str_text(&ver))) {
        ladybird_unpack(&tmp, str_text(&url), str_text(&sha));
        deb_place(&tmp, LADYBIRD_DIR, str_text(&ver));
        bld_link_bin(LADYBIRD_DIR "/bin/ladybird", "ladybird");
        bld_refresh_desktop_db("/usr/share/applications");
    }
    str_freev(&ver, &url, &sha, &have, &tmp, (Str *)NULL);
    return 1;
}

/* --- CurseForge (vendor .deb) --------------------------------------------
 * The vendor publishes a .deb and an AppImage, with no repository: apt gets
 * the .deb, Fedora its contents. The feed is the one the app reads to update
 * itself. */
#define CURSEFORGE_FEED "https://curseforge.overwolf.com/electron/linux/"

/* curseforge_installed -- the installed version into have, as dotted numbers;
 * empty when there is none. The deb writes 1.342.0-45837 as
 * 1.342.0~45837-45837. */
static void curseforge_installed(Str *have, int apt) {
    char *cut;

    if (!apt) {
        bld_read_stamp(have, "/opt/CurseForge/.osr-version");
        return;
    }
    osr_pkg_native_version(have, "curseforge");
    if (have->len == 0) return;
    cut = strrchr(have->p, '-');
    if (cut != NULL) *cut = '\0';
    cut = strchr(have->p, '~');
    if (cut != NULL) *cut = '.';
    have->len = strlen(have->p);
}

/* provide_curseforge -- install or upgrade CurseForge from the vendor's newest
 * .deb. A failed lookup keeps an installed one. */
static int provide_curseforge(void) {
    static const char *const deps[] = { "curseforge-deps", NULL };
    int apt = strcmp(osr_mod_pkg(), "apt") == 0;
    Str feed, file, url, ver, have, tmp;
    const char *p;

    str_initv(&feed, &file, &url, &ver, &have, &tmp, (Str *)NULL);
    curseforge_installed(&have, apt);
    str_setz(&file, "CurseForge_", (const char *)NULL);
    (void)osr_fetch_buffer(&feed, CURSEFORGE_FEED "latest-linux.yml");
    p = strstr(str_text(&feed), "version: ");
    for (p = p ? p + 9 : ""; *p != '\0' && !is_space(*p); p++) {
        str_addc(&file, *p);
        str_addc(&ver, (char)(*p == '-' ? '.' : *p));
    }
    str_addz(&file, "_amd64.deb");
    str_setz(&url, CURSEFORGE_FEED, file.p, (const char *)NULL);

    if (ver.len == 0) {
        if (have.len == 0) osr_die("failed to resolve the latest CurseForge");
        osr_warnf("could not look up the latest CurseForge - keeping %s",
                  have.p);
    } else if (bld_version_plan("CurseForge", str_text(&have), ver.p)) {
        if (apt) {
            (void)bld_install_local_pkg(url.p, file.p, "CurseForge");
        } else {
            bld_pkg(deps);
            deb_unpack(&tmp, url.p, "/opt/CurseForge/curseforge", "CurseForge");
            deb_place(&tmp, "/opt/CurseForge", ver.p);
            (void)osr_chmod("4755", "/opt/CurseForge/chrome-sandbox", 1);
            bld_link_bin("/opt/CurseForge/curseforge", "curseforge");
            bld_refresh_desktop_db("/usr/share/applications");
        }
    }
    str_freev(&feed, &file, &url, &ver, &have, &tmp, (Str *)NULL);
    return 1;
}

/* --- Oracle SQL Developer (vendor zip) -----------------------------------
 * Oracle publishes one platform-neutral zip (sqldeveloper-<version>-no-jre.zip)
 * plus a noarch RPM; the zip needs no package manager and no login, so it is
 * the route everywhere. OSR_SQLDEVELOPER_PREFIX is the one tree this builder
 * owns, and its version is read back from the tree, as for DataGrip.
 *
 * The no-jre zip carries no JDK and the launcher would prompt for one on
 * stdin. modules/sqldeveloper.c installs JDK 17 and this builder pins it,
 * because the distro's default `java` is often another major. */
#define SQLDEV_PREFIX "/opt/sqldeveloper"
#define SQLDEV_PAGE \
    "https://www.oracle.com/database/sqldeveloper/technologies/download/"
#define SQLDEV_XRENDER "-Dsun.java2d.xrender=false"
#define SQLDEV_BIN     "/usr/local/bin/sqldeveloper"
#define SQLDEV_XMX     "1024M"

/* sqldev_prefix -- $OSR_SQLDEVELOPER_PREFIX, else SQLDEV_PREFIX. */
static const char *sqldev_prefix(void) {
    return env_str("OSR_SQLDEVELOPER_PREFIX", SQLDEV_PREFIX);
}

/* sd_path -- <prefix><suffix>, in one shared buffer that the next call
 * overwrites. */
static const char *sd_path(const char *suffix) {
    static Str held;
    static int ready = 0;
    if (!ready) {
        str_init(&held);
        ready = 1;
    }
    str_setz(&held, sqldev_prefix(), suffix, (const char *)NULL);
    return str_text(&held);
}

/* sqldev_latest -- the current zip's URL and version, scraped off Oracle's
 * download page: the version is the part of the linked name between
 * "sqldeveloper-" and "-no-jre.zip". Dies when the page has no such link. */
static void sqldev_latest(Str *ver, Str *url) {
    const char *tail = "-no-jre.zip";
    Str page;
    const char *text, *hit, *start, *dash;

    str_init(&page);
    if (!osr_fetch_buffer(&page, SQLDEV_PAGE))
        osr_die("failed to read the Oracle SQL Developer download page");

    text = str_text(&page);
    str_reset(url);
    for (hit = strstr(text, tail); hit != NULL; hit = strstr(hit + 1, tail)) {
        /* Back up to the delimiter of the href this name sits in. */
        for (start = hit; start > text && *start != '"' && *start != '\''
                          && *start != '>' && *start != ' ';
             start--);
        if (*start == '"' || *start == '\'' || *start == '>' || *start == ' ')
            start++;
        if (strncmp(start, "https://", 8) != 0) continue;
        if (strstr(start, "sqldeveloper-") == NULL) continue;
        str_add(url, start, (size_t)(hit - start) + strlen(tail));
        break;
    }
    str_free(&page);

    if (url->len == 0)
        osr_die(
            "could not find the sqldeveloper-<version>-no-jre.zip link on %s",
            SQLDEV_PAGE);

    dash = strstr(str_text(url), "sqldeveloper-");
    dash += strlen("sqldeveloper-");
    str_reset(ver);
    str_add(ver, dash, strlen(dash) - strlen(tail));
    if (ver->len == 0)
        osr_die("could not read the SQL Developer version out of %s",
                str_text(url));
}

/* sqldev_version_at -- VER_FULL out of the version.properties of the tree at
 * dir; 0 when it has none. */
static int sqldev_version_at(Str *out, const char *dir) {
    Str path;
    char *text;
    size_t len;
    const char *p;

    str_init(&path);
    str_addzz(&path, dir, "/sqldeveloper/bin/version.properties",
              (const char *)NULL);
    text = slurp(str_text(&path), &len);
    str_free(&path);
    if (text == NULL) return 0;

    str_reset(out);
    p = strstr(text, "VER_FULL=");
    if (p != NULL) {
        p += strlen("VER_FULL=");
        while (*p != '\0' && *p != '\n' && *p != '\r') str_addc(out, *p++);
    }
    free(text);
    return out->len > 0;
}

/* sqldev_jdk_home -- a JDK 17 home under /usr/lib/jvm
 * ($OSR_SQLDEVELOPER_JVM_DIR for a test) into out, 0 when there is none.
 * Debian, Arch, Fedora, Alpine and Void all put their JDKs there, under a
 * name carrying the major version. */
static int sqldev_jdk_home(Str *out) {
    const char *dir = env_str("OSR_SQLDEVELOPER_JVM_DIR", "/usr/lib/jvm");
    Str names;
    size_t pos = 0;
    Line line;
    int found = 0;

    str_init(&names);
    osr_list_dir(&names, dir, NULL, NULL);
    while (!found && next_line(str_text(&names), names.len, &pos, &line)) {
        Str path;
        str_init(&path);
        str_addzz(&path, dir, "/", (const char *)NULL);
        str_add(&path, line.start, line.len);
        str_addz(&path, "/bin/java");
        if (bld_has_text(line.start, line.len, "17")
            && file_exists(str_text(&path))) {
            str_setz(out, dir, "/", (const char *)NULL);
            str_add(out, line.start, line.len);
            found = 1;
        }
        str_free(&path);
    }
    str_free(&names);
    return found;
}

/* sqldev_clear_stale_user_pin -- comment out each SetJavaHome in the
 * per-user ~/.sqldeveloper/<version>/product.conf whose JDK has no bin/java.
 * That file survives reinstalls and overrides the tree's pin, and a dead one
 * leaves the launcher prompting for a JDK with no terminal: it seems to hang.
 * A pin to a JDK that exists is left alone. */
static void sqldev_clear_stale_user_pin(void) {
    /* Over 40 lines: a loop over versions around a loop over lines. */
    Str dir, names, conf, text, java;
    size_t pos = 0;
    Line ver;

    str_init(&dir);
    str_addzz(&dir, osr_home(), "/.sqldeveloper", (const char *)NULL);
    str_init(&names);
    osr_list_dir(&names, str_text(&dir), NULL, NULL);
    str_init(&conf);
    str_init(&text);
    str_init(&java);

    while (next_line(str_text(&names), names.len, &pos, &ver)) {
        char *had;
        size_t len, at = 0;
        Line line;
        int stale = 0;

        str_setz(&conf, str_text(&dir), "/", (const char *)NULL);
        str_add(&conf, ver.start, ver.len);
        str_addz(&conf, "/product.conf");
        had = slurp(str_text(&conf), &len);
        if (had == NULL) continue;

        str_reset(&text);
        while (next_line(had, len, &at, &line)) {
            if (line.len > 12 && strncmp(line.start, "SetJavaHome ", 12) == 0) {
                str_reset(&java);
                str_add(&java, line.start + 12, line.len - 12);
                str_trim_trailing(&java, '\r');
                str_trim_trailing(&java, ' ');
                str_addz(&java, "/bin/java");
                if (!file_exists(str_text(&java))) {
                    str_addz(&text, "# ");
                    stale = 1;
                }
            }
            str_add(&text, line.start, line.len);
            str_addc(&text, '\n');
        }
        free(had);
        if (stale) {
            (void)osr_write_user(str_text(&conf), str_text(&text));
            osr_infof(
                "commented out a stale SetJavaHome in %s - it pointed at a "
                "JDK that is gone, and it overrides the system pin",
                str_text(&conf));
        }
    }
    str_freev(&dir, &names, &conf, &text, &java, (Str *)NULL);
}

/* sqldev_pin_jdk -- append the directives this install needs to the tree's
 * sqldeveloper/bin/sqldeveloper.conf, keeping Oracle's VM options. A
 * directive already present is left as it is, edited or not. The jdk.conf
 * beside it is in nobody's include chain (sqldeveloper.conf -> ide.conf ->
 * ide/bin/jdk.conf), so a directive there reaches no JVM.
 *   SetJavaHome    the JDK 17, so the launcher does not prompt for one.
 *   xrender=false  Java2D's XRender pipeline dies on XWayland with
 *                  "RenderBadPicture (invalid Picture parameter)".
 *   heap           OSR_SQLDEVELOPER_XMX instead of ide.conf's 2G, and idle
 *                  heap handed back to the OS. As Add64VMOption: the launcher
 *                  adds that bucket after every conf file, so only a later
 *                  entry in it beats ide.conf's -Xmx2G. */
static void sqldev_pin_jdk(void) {
    /* Over 40 lines: three directives, each appended only when missing. */
    const char *conf = sd_path("/sqldeveloper/bin/sqldeveloper.conf");
    Str home, text, xmx;
    char *had;
    size_t len;
    int changed = 0;

    sqldev_clear_stale_user_pin();

    str_init(&home);
    if (!sqldev_jdk_home(&home))
        osr_warn(
            "no JDK 17 found under /usr/lib/jvm - SQL Developer will search "
            "PATH and ask for a JDK on first launch if it finds none");

    had = slurp(conf, &len);
    str_init(&text);
    if (had != NULL) {
        str_add(&text, had, len);
        if (text.len > 0 && text.p[text.len - 1] != '\n') str_addc(&text, '\n');
    }
    if (home.len > 0
        && (had == NULL || !bld_has_text(had, len, "\nSetJavaHome "))) {
        str_addzz(&text, "SetJavaHome ", str_text(&home), "\n",
                  (const char *)NULL);
        osr_infof("SQL Developer will run on %s", str_text(&home));
        changed = 1;
    }
    /* The needle carries the leading newline: the vendor file ships this
     * option as a commented-out example. */
    if (had == NULL
        || !bld_has_text(had, len, "\nAddVMOption " SQLDEV_XRENDER)) {
        str_addzz(&text, "AddVMOption ", SQLDEV_XRENDER, "\n",
                  (const char *)NULL);
        changed = 1;
    }
    str_init(&xmx);
    str_addz(&xmx, env_str("OSR_SQLDEVELOPER_XMX", SQLDEV_XMX));
    if (had == NULL || !bld_has_text(had, len, "Add64VMOption -Xmx")) {
        str_addzz(&text, "Add64VMOption -Xmx", str_text(&xmx), "\n",
                  "Add64VMOption -Xms64M\n"
                  /* The JVM refuses a MinHeapFreeRatio (40 by default) above
                   * MaxHeapFreeRatio, so both are set. */
                  "Add64VMOption -XX:MinHeapFreeRatio=10\n"
                  "Add64VMOption -XX:MaxHeapFreeRatio=30\n"
                  "Add64VMOption -XX:G1PeriodicGCInterval=300000\n",
                  (const char *)NULL);
        osr_infof("SQL Developer heap capped at %s (OSR_SQLDEVELOPER_XMX), "
                  "down from Oracle's 2G",
                  str_text(&xmx));
        changed = 1;
    }
    free(had);
    if (changed) (void)osr_write_root(conf, str_text(&text));
    str_freev(&home, &text, &xmx, (Str *)NULL);
}

/* sqldev_desktop_entry -- a wrapper on PATH and a menu entry, which the zip
 * does not ship; both run sqldeveloper/bin/sqldeveloper, since the tree's
 * sqldeveloper.sh is only correct when reached as itself. Rerun-safe, so it
 * repairs a lost entry. Dies when the tree has no launcher.
 *
 * The wrapper's path is removed before it is written: tee follows a symlink,
 * and a link left there into the tree would make the wrapper overwrite the
 * very script it execs, which then spins at 100% CPU. */
static void sqldev_desktop_entry(void) {
    Str entry, icon, exe;

    /* sd_path hands back one shared buffer, so the launcher path is copied
     * before the icon lookup overwrites it. */
    str_init(&exe);
    str_addz(&exe, sd_path("/sqldeveloper/bin/sqldeveloper"));
    if (!file_exists(str_text(&exe)))
        osr_die("no sqldeveloper/bin/sqldeveloper under %s", sqldev_prefix());
    (void)osr_chmod("755", exe.p, 1);

    str_init(&entry);
    str_addzz(&entry, "#!/bin/sh\ncd ", sd_path("/sqldeveloper/bin"),
              " || exit 1\nexec bash sqldeveloper \"$@\"\n",
              (const char *)NULL);
    bld_rm_rf_root(SQLDEV_BIN);
    (void)osr_write_root(SQLDEV_BIN, str_text(&entry));
    (void)osr_chmod("755", (char *)SQLDEV_BIN, 1);
    str_reset(&entry);

    str_init(&icon);
    str_addz(&icon, sd_path("/icon.png"));
    str_addzz(&entry,
              "[Desktop Entry]\nName=Oracle SQL Developer\n"
              "Comment=Database IDE for Oracle Database\nExec=" SQLDEV_BIN
              "\nIcon=",
              file_exists(str_text(&icon)) ? str_text(&icon) : "sqldeveloper",
              (const char *)NULL);
    str_addz(&entry, "\nTerminal=false\nType=Application\n"
                     "Categories=Development;IDE;Database;\n"
                     "Keywords=sql;database;oracle;\n"
                     "StartupNotify=true\nStartupWMClass=sqldeveloper\n");
    (void)osr_write_root("/usr/share/applications/sqldeveloper.desktop",
                         str_text(&entry));
    bld_refresh_desktop_db("/usr/share/applications");

    str_freev(&exe, &icon, &entry, (Str *)NULL);
}

/* provide_sqldeveloper -- install or upgrade SQL Developer from the vendor
 * zip, comparing the tree's version with the download page's (§2), then pin
 * its JDK and write its launchers. */
static int provide_sqldeveloper(void) {
    Str ver, url, have;
    long size;

    str_initv(&ver, &url, (Str *)NULL);
    sqldev_latest(&ver, &url);
    if (osr_pkg_native_installed("sqldeveloper"))
        osr_warn(
            "a native 'sqldeveloper' package is installed - separate from " SQLDEV_PREFIX
            ", not upgraded here");

    str_init(&have);
    if (sqldev_version_at(&have, sqldev_prefix())
        && strcmp(str_text(&have), str_text(&ver)) == 0) {
        osr_info_installed("SQL Developer", str_text(&ver));
        sqldev_pin_jdk();
        sqldev_desktop_entry();
        str_freev(&ver, &url, &have, (Str *)NULL);
        return 1;
    }
    if (have.len > 0)
        osr_infof("upgrading SQL Developer %s -> %s", str_text(&have),
                  str_text(&ver));
    else
        osr_infof("installing SQL Developer %s", str_text(&ver));
    str_free(&have);

    size = osr_fetch_remote_size(str_text(&url));
    if (size < 0) size = 0;
    osr_infof("downloading the SQL Developer zip (%ld MiB)", size / 1048576);
    bld_opt_install_tree(sqldev_prefix(), str_text(&url), size,
                         "sqldeveloper.sh", "sqldeveloper");
    (void)osr_chown_r("0:0", sqldev_prefix());
    sqldev_pin_jdk();
    sqldev_desktop_entry();

    str_freev(&ver, &url, (Str *)NULL);
    return 1;
}

/* --- the registry ---------------------------------------------------- */

const Builder bld_opt[] = {
    { "provide_thunderbird_tarball", provide_thunderbird_tarball, 1, 0 },
    { "provide_datagrip", provide_datagrip, 1, 0 },
    { "provide_telegram", provide_telegram, 1, 0 },
    { "provide_sqldeveloper", provide_sqldeveloper, 1, 0 },
    { "provide_yandex_browser_deb", provide_yandex_browser_deb, 1, 0 },
    { "provide_google_chrome_deb", provide_google_chrome_deb, 1, 0 },
    { "provide_ladybird_appimage", provide_ladybird_appimage, 1, 0 },
    { "provide_curseforge", provide_curseforge, 1, 0 },
    { "provide_zen_browser", provide_zen_browser, 1, 0 },
    { NULL, NULL, 0, 0 }
};
