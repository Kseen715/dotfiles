/* lib/gnome.c -- GNOME session detection, custom keybindings and Shell
 * extensions; `osr gnome`. See lib/gnome.h.
 *
 * C89 + POSIX.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "module.h"

#include "cmds.h"
#include "fetch.h"
#include "gnome.h"

#define MEDIA_KEYS "org.gnome.settings-daemon.plugins.media-keys"
#define CUSTOM_KEY MEDIA_KEYS ".custom-keybinding"
#define CUSTOM_PATH \
    "/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/"

/* The four schemas that can hold a chord upstream. list-recursively prints
 * "<schema> <key> <value>" per key, so field 2 is the key name. */
static const char *const KEY_SCHEMAS[] = {
    "org.gnome.shell.keybindings", "org.gnome.desktop.wm.keybindings",
    "org.gnome.mutter.keybindings", "org.gnome.mutter.wayland.keybindings", NULL
};

const char *osr_gsettings(void) {
    /* Prefixes of package managers with a parallel userland, whose glib comes
     * without the dconf GIO module. */
    static const char *const foreign[] = {
        "/home/linuxbrew/.linuxbrew/", "/opt/homebrew/", "/nix/store/",
        "/var/lib/flatpak/",           "/snap/",         NULL
    };
    static const char *const sys[] = { "/usr/bin/gsettings", "/bin/gsettings",
                                       NULL };
    static char chosen[512];
    Str found;
    size_t i, j;

    if (chosen[0] != '\0') return chosen;
    osr_copy_bounded(chosen, sizeof(chosen), "gsettings");

    str_init(&found);
    if (osr_path_lookup("gsettings", &found)) {
        for (i = 0; foreign[i] != NULL; i++) {
            size_t n = strlen(foreign[i]);
            if (found.len < n || strncmp(str_text(&found), foreign[i], n) != 0)
                continue;
            /* With no system one, the foreign binary stays: a keyfile write
             * beats no write at all. */
            for (j = 0; sys[j] != NULL; j++) {
                if (access(sys[j], X_OK) != 0) continue;
                osr_copy_bounded(chosen, sizeof(chosen), sys[j]);
                break;
            }
            break;
        }
    }
    str_free(&found);
    return chosen;
}

int osr_gnome_is_session(void) {
    const char *cur = env_str("XDG_CURRENT_DESKTOP", "");
    const char *ses = env_str("XDG_SESSION_DESKTOP", "");
    return strstr(cur, "GNOME") != NULL || strstr(cur, "gnome") != NULL
           || strstr(ses, "GNOME") != NULL || strstr(ses, "gnome") != NULL;
}

/* gs_get -- `gsettings get <schema> <key>` as the riced account, appended to
 * out without its trailing newline; empty when gsettings answered nothing. */
static void gs_get(Str *out, const char *schema, const char *key) {
    char *argv[5];

    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"get";
    argv[2] = (char *)schema;
    argv[3] = (char *)key;
    argv[4] = NULL;
    (void)osr_run_user_capture(argv, out);
    str_trim_trailing(out, '\n');
}

/* gs_set -- `gsettings set <schema> <key> <value>` as the riced account;
 * returns its exit status. */
static int gs_set(const char *schema, const char *key, const char *value) {
    char *argv[6];

    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"set";
    argv[2] = (char *)schema;
    argv[3] = (char *)key;
    argv[4] = (char *)value;
    argv[5] = NULL;
    return osr_run_user(argv);
}

/* list_append -- the gsettings string list `list` with 'item' appended, into
 * out. The list is kept when it holds `marker`, a byte every element carries;
 * else a new one starts, as gsettings spells empty "@as []", "[]" or "''". */
static void list_append(Str *out, const Str *list, const char *item,
                        char marker) {
    size_t len = list->len;

    if (strchr(str_text(list), marker) != NULL) {
        if (len > 0 && str_text(list)[len - 1] == ']') len--;
        str_add(out, str_text(list), len);
        str_addz(out, ", '");
    } else {
        str_addz(out, "['");
    }
    str_addzz(out, item, "']", (const char *)NULL);
}

/* list_without -- the gsettings string list `list` rebuilt into out without
 * the element equal to item; 1 when item was in it. Rebuilt from the quoted
 * elements rather than spliced, so first, middle, last and only element and
 * every spelling of empty are one case. */
static int list_without(Str *out, const Str *list, const Str *item) {
    const char *p = str_text(list);
    const char *end = p + list->len;
    int found = 0;
    int count = 0;

    str_addc(out, '[');
    while (p < end) {
        const char *start;
        const char *close;
        p = memchr(p, '\'', (size_t)(end - p));
        if (p == NULL) break;
        start = p + 1;
        close = memchr(start, '\'', (size_t)(end - start));
        if (close == NULL) break;
        if ((size_t)(close - start) == item->len
            && memcmp(start, str_text(item), item->len) == 0) {
            found = 1;
        } else {
            if (count++ > 0) str_addz(out, ", ");
            str_addc(out, '\'');
            str_add(out, start, (size_t)(close - start));
            str_addc(out, '\'');
        }
        p = close + 1;
    }
    str_addc(out, ']');
    return found;
}

/* ci_contains -- a case-insensitive substring search over n bytes. */
static int ci_contains(const char *hay, size_t n, const char *needle) {
    size_t need = strlen(needle);
    size_t i;
    size_t j;

    if (need == 0) return 1;
    if (n < need) return 0;
    for (i = 0; i + need <= n; i++) {
        for (j = 0; j < need; j++) {
            char a = hay[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
        }
        if (j == need) return 1;
    }
    return 0;
}

/* field2 -- the text between the first and the second space of one listing
 * line, the key name, appended to out. Nothing for a line with no space: that
 * is a continuation gsettings wrapped, and its value is not a key name. */
static void field2(Str *out, const Line *line) {
    const char *p = line->start;
    const char *end = line->start + line->len;
    const char *start;

    while (p < end && *p != ' ') p++;
    if (p >= end) return;
    p++;
    start = p;
    while (p < end && *p != ' ') p++;
    str_add(out, start, (size_t)(p - start));
}

/* free_in_schema -- set to [] every key of schema whose value holds quoted
 * (the chord in single quotes); 1 when it freed any. */
static int free_in_schema(const char *schema, const char *quoted,
                          const char *binding) {
    Str listing, key;
    size_t pos = 0;
    Line line;
    char *argv[6];
    int freed = 0;

    str_initv(&listing, &key, (Str *)NULL);
    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"list-recursively";
    argv[2] = (char *)schema;
    argv[3] = NULL;
    (void)osr_run_user_capture(argv, &listing);

    argv[1] = (char *)"set";
    argv[4] = (char *)"[]";
    argv[5] = NULL;
    while (next_line(str_text(&listing), listing.len, &pos, &line)) {
        if (!ci_contains(line.start, line.len, quoted)) continue;
        str_reset(&key);
        field2(&key, &line);
        if (key.len == 0) continue;
        argv[3] = (char *)str_text(&key);
        /* Best effort: a read-only key must not end the run. */
        (void)osr_run_user_quiet(argv);
        osr_infof("  freed %s from %s.%s", binding, schema, str_text(&key));
        freed = 1;
    }
    str_freev(&key, &listing, (Str *)NULL);
    return freed;
}

int osr_gnome_free_binding(const char *binding) {
    Str quoted;
    int freed = 0;
    size_t i;

    /* Quoted on both sides, so "<Super>r" does not match "<Shift><Super>r". */
    str_init(&quoted);
    str_addzz(&quoted, "'", binding, "'", (const char *)NULL);
    for (i = 0; KEY_SCHEMAS[i] != NULL; i++)
        if (free_in_schema(KEY_SCHEMAS[i], str_text(&quoted), binding))
            freed = 1;

    if (!freed)
        osr_infof(
            "  %s was not bound to a known GNOME Shell key -- nothing to unbind",
            binding);
    str_free(&quoted);
    return 1;
}

/* custom_paths -- the dconf path of custom shortcut <id> into path, and the
 * relocatable schema gsettings addresses it by into child. */
static void custom_paths(Str *path, Str *child, const char *id) {
    str_addzz(path, CUSTOM_PATH, id, "/", (const char *)NULL);
    str_addzz(child, CUSTOM_KEY, ":", str_text(path), (const char *)NULL);
}

int osr_gnome_keybind(const char *id, const char *name, const char *binding,
                      const char *command) {
    Str path, child, existing, value;

    str_initv(&path, &child, &existing, &value, (Str *)NULL);
    custom_paths(&path, &child, id);
    gs_get(&existing, MEDIA_KEYS, "custom-keybindings");

    if (strstr(str_text(&existing), str_text(&path)) != NULL) {
        osr_infof("  %s %s shortcut already registered", id, binding);
    } else {
        (void)gs_set(str_text(&child), "name", name);
        (void)gs_set(str_text(&child), "binding", binding);
        (void)gs_set(str_text(&child), "command", command);
        /* Every element is a dconf path: a '/' marks a list to keep. */
        list_append(&value, &existing, str_text(&path), '/');
        (void)gs_set(MEDIA_KEYS, "custom-keybindings", str_text(&value));
        osr_infof("  %s %s shortcut registered at %s", id, binding,
                  str_text(&path));
    }
    str_freev(&path, &child, &existing, &value, (Str *)NULL);
    return 1;
}

int osr_gnome_keybind_upgrade(const char *id, const char *old_command,
                              const char *command) {
    Str path, child, held;
    const char *p;
    size_t len;
    int stale;

    str_initv(&path, &child, &held, (Str *)NULL);
    custom_paths(&path, &child, id);
    gs_get(&held, str_text(&child), "command");

    /* gsettings prints a string quoted, ' or " by its content. */
    p = str_text(&held);
    len = held.len;
    if (len >= 2 && (p[0] == '\'' || p[0] == '"') && p[len - 1] == p[0]) {
        p++;
        len -= 2;
    }
    stale = len == strlen(old_command) && strncmp(p, old_command, len) == 0;
    if (stale) {
        (void)gs_set(str_text(&child), "command", command);
        osr_infof("  %s shortcut command updated", id);
    }
    str_freev(&path, &child, &held, (Str *)NULL);
    return stale;
}

int osr_gnome_unkeybind(const char *id) {
    Str path, child, existing, kept;
    char *argv[4];
    int found;

    str_initv(&path, &child, &existing, &kept, (Str *)NULL);
    custom_paths(&path, &child, id);
    gs_get(&existing, MEDIA_KEYS, "custom-keybindings");

    found = list_without(&kept, &existing, &path);
    if (found) {
        (void)gs_set(MEDIA_KEYS, "custom-keybindings", str_text(&kept));
        /* dconf keeps the child keys after the list entry goes: reset them,
         * or the next module to register this id inherits a stale name and
         * command. */
        argv[0] = (char *)osr_gsettings();
        argv[1] = (char *)"reset-recursively";
        argv[2] = (char *)str_text(&child);
        argv[3] = NULL;
        (void)osr_run_user_quiet(argv);
        osr_infof("  removed the %s shortcut at %s", id, str_text(&path));
    }
    str_freev(&path, &child, &existing, &kept, (Str *)NULL);
    return found;
}

/* --- shell extensions ----------------------------------------------------- */

/* shell_major -- "50" out of `gnome-shell --version`'s "GNOME Shell 50.1",
 * appended to out. The extensions API keys its builds on the major alone. */
static void shell_major(Str *out) {
    Str raw;
    char *argv[3];
    const char *p;

    str_init(&raw);
    argv[0] = (char *)"gnome-shell";
    argv[1] = (char *)"--version";
    argv[2] = NULL;
    (void)osr_run_capture(argv, &raw);
    p = str_text(&raw);
    while (*p != '\0' && (*p < '0' || *p > '9')) p++;
    while (*p >= '0' && *p <= '9') str_addc(out, *p++);
    str_free(&raw);
}

/* ext_data_home -- "XDG_DATA_HOME=<home>/.local/share" for every
 * gnome-extensions call, from the riced account's home (§8) rather than
 * inherited: a snap-confined terminal (VS Code's) points XDG_DATA_HOME inside
 * the snap and `sudo osr` at root's, where the Shell never looks. */
static void ext_data_home(Str *out) {
    str_addzz(out, "XDG_DATA_HOME=", osr_mod_home(), "/.local/share",
              (const char *)NULL);
}

/* ext_install_zip -- download the zip the API named and hand it to
 * gnome-extensions; 1 when it installed. */
static int ext_install_zip(const char *url, const char *zip) {
    Str dl, data_home;
    char *argv[7];
    int ok = 0;

    str_initv(&dl, &data_home, (Str *)NULL);
    str_addzz(&dl, "https://extensions.gnome.org", url, (const char *)NULL);
    ext_data_home(&data_home);
    if (osr_fetch_download(str_text(&dl), zip, 0)) {
        argv[0] = (char *)"env";
        argv[1] = (char *)str_text(&data_home);
        argv[2] = (char *)"gnome-extensions";
        argv[3] = (char *)"install";
        argv[4] = (char *)"--force";
        argv[5] = (char *)zip;
        argv[6] = NULL;
        ok = osr_run_user(argv) == 0;
    }
    (void)unlink(zip);
    str_freev(&dl, &data_home, (Str *)NULL);
    return ok;
}

/* ext_fetch -- the step body: ask the API for the build matching this Shell,
 * then install it. ctx is the UUID. 1 when it installed. */
static int ext_fetch(void *ctx) {
    const char *uuid = (const char *)ctx;
    Str major, json, url, zip, query;
    int ok = 0;

    str_initv(&major, &json, &url, &zip, &query, (Str *)NULL);
    shell_major(&major);
    str_addzz(&query,
              "https://extensions.gnome.org/extension-info/?uuid=", uuid,
              "&shell_version=", str_text(&major), (const char *)NULL);
    str_addzz(&zip, env_str("TMPDIR", "/tmp"), "/", uuid, ".zip",
              (const char *)NULL);

    if (osr_fetch_buffer(&json, str_text(&query))
        && osr_json_string_field(&url, str_text(&json), "download_url")
        && url.len > 0)
        ok = ext_install_zip(str_text(&url), str_text(&zip));
    else
        osr_warnf("no build of %s for GNOME %s", uuid, str_text(&major));

    str_freev(&major, &json, &url, &zip, &query, (Str *)NULL);
    return ok;
}

/* ext_enable -- add the UUID to org.gnome.shell enabled-extensions, keeping
 * every other extension in it (§5). The key, not `gnome-extensions enable`:
 * that asks the running Shell, which answers "Extension doesn't exist" for
 * one unpacked a second ago; the key is what the Shell reads at startup. */
static void ext_enable(const char *uuid) {
    Str existing, quoted, value;

    str_initv(&existing, &quoted, &value, (Str *)NULL);
    str_addzz(&quoted, "'", uuid, "'", (const char *)NULL);
    gs_get(&existing, "org.gnome.shell", "enabled-extensions");

    if (strstr(str_text(&existing), str_text(&quoted)) != NULL) {
        osr_infof("  %s already enabled", uuid);
    } else {
        list_append(&value, &existing, uuid, '\'');
        if (gs_set("org.gnome.shell", "enabled-extensions", str_text(&value))
            != 0)
            osr_warnf("%s installed but not enabled - enable it in Extensions",
                      uuid);
    }
    str_freev(&existing, &quoted, &value, (Str *)NULL);
}

int osr_gnome_extension_install(const char *desc, const char *uuid) {
    /* No Shell to load it: an unpacked extension is a dead directory. */
    if (!osr_have_cmd("gnome-shell")) {
        osr_warnf("gnome-shell not found - skipping %s", uuid);
        return 0;
    }
    if (!osr_step_try(desc, ext_fetch, (void *)uuid)) return 0;

    ext_enable(uuid);
    return 1;
}

/* gnome_usage -- `osr gnome`'s usage on stderr; returns exit status 2. */
static int gnome_usage(void) {
    fputs("usage: osr gnome <subcommand> [args]\n\n", stderr);
    fputs("  is-session                     exit 0 in a GNOME session\n",
          stderr);
    fputs(
        "  free-binding <chord>           unbind it from every GNOME Shell key\n",
        stderr);
    fputs(
        "  keybind <id> <name> <chord> <command>   register a custom shortcut\n",
        stderr);
    return 2;
}

int osr_gnome_main(int argc, char **argv) {
    if (argc < 2) return gnome_usage();

    if (strcmp(argv[1], "is-session") == 0 && argc == 2)
        return osr_gnome_is_session() ? 0 : 1;
    if (strcmp(argv[1], "free-binding") == 0 && argc == 3)
        return osr_gnome_free_binding(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "keybind") == 0 && argc == 6)
        return osr_gnome_keybind(argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;

    return gnome_usage();
}
