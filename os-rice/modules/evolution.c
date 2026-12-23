/* modules/evolution.c -- Evolution mail/calendar/contacts, made to look like a
 * current client.
 *
 * Evolution's appearance comes from three places, and only one of them is a
 * config file:
 *
 *   1. GSettings      layout, density, whether HTML mail is allowed to paint
 *                     its own white background over your dark theme
 *   2. a scoped GTK   Evolution is GTK3 and reads the global gtk.css, so the
 *      theme          rice's tweaks are shipped as a *private theme* the
 *                     .desktop override selects with GTK_THEME. That keeps
 *                     the rounded header-bar look off every other GTK app.
 *   3. fonts          the message body is WebKit; it uses its own font settings
 *                     unless you tell it to follow the desktop
 *
 * GSettings keys come and go between Evolution releases, so each one is applied
 * only if the installed schema actually has it (`gsettings list-keys`). A key
 * this version does not know is a skipped line, not a failed module (§9).
 *
 * evolution-ews is the Exchange/Office365 backend: without it such an account
 * cannot be added at all, and it is a separate package everywhere.
 *
 * The two support packages are what the GSettings half runs on:
 *   dconf   the GSettings *backend*. Without it GSettings falls back to the
 *           memory backend and every `gsettings set` is discarded at logout.
 *   glib2   ships the `gsettings` binary itself. All the per-distro spellings
 *           are absorbed by pkgmap rows (§1), so this list stays one list.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/gnome.h"
#include "../lib/common.h"

#include <stddef.h>

OSR_MODULE("evolution", evolution, OSR_POSIX, THEMABLE)

/* trim_line -- the len bytes at start into out, without leading blanks, a
 * trailing comment and trailing blanks. Only a # after whitespace starts a
 * comment, so a hex color (`citation-color '#d98cae'`) survives; a whole-line
 * comment is left for the caller to skip by its first character. */
static void trim_line(Str *out, const char *start, size_t len) {
    size_t i = 0, j, end = len;

    while (i < len && is_space(start[i])) i++;
    for (j = i; j + 1 < len; j++) {
        if (is_space(start[j]) && start[j + 1] == '#') {
            end = j;
            break;
        }
    }
    while (end > i && is_space(start[end - 1])) end--;
    str_add(out, start + i, end - i);
}

/* after_word -- the remainder past word and its one separating space, or the
 * whole string when it is not followed by one. */
static const char *after_word(const char *line, const char *word) {
    size_t n = strlen(word);
    if (strncmp(line, word, n) == 0 && line[n] == ' ') return line + n + 1;
    return line;
}

/* first_word -- s up to its first space, appended to out. */
static void first_word(Str *out, const char *s) {
    size_t i = 0;
    while (s[i] != '\0' && s[i] != ' ') i++;
    str_add(out, s, i);
}

/* has_key -- does the installed schema have key? `gsettings list-keys`, as
 * OSR_USER, matched by whole line. */
static int has_key(const char *schema, const char *key) {
    Str out;
    char *argv[4];
    size_t pos = 0;
    Line line;
    size_t klen = strlen(key);
    int found = 0;

    str_init(&out);
    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"list-keys";
    argv[2] = (char *)schema;
    argv[3] = NULL;
    if (osr_run_user_capture(argv, &out)) {
        while (!found && next_line(str_text(&out), out.len, &pos, &line))
            if (line.len == klen && strncmp(line.start, key, klen) == 0)
                found = 1;
    }
    str_free(&out);
    return found;
}

/* apply_setting -- one trimmed `<schema> <key> <value>` line, set as
 * OSR_USER when the installed schema has the key; counted into set or skip.
 * A line missing a field is ignored. */
static void apply_setting(const char *line, long *set, long *skip) {
    Str schema, key;
    const char *rest, *val;
    char *argv[6];

    str_initv(&schema, &key, (Str *)NULL);
    first_word(&schema, line);
    rest = after_word(line, str_text(&schema));
    first_word(&key, rest);
    val = after_word(rest, str_text(&key));

    if (schema.len == 0 || key.len == 0 || *val == '\0') {
        str_freev(&schema, &key, (Str *)NULL);
        return;
    }
    if (has_key(str_text(&schema), str_text(&key))) {
        argv[0] = (char *)osr_gsettings();
        argv[1] = (char *)"set";
        argv[2] = schema.p;
        argv[3] = key.p;
        argv[4] = (char *)val;
        argv[5] = NULL;
        if (osr_run_user_quiet(argv) == 0)
            (*set)++;
        else
            osr_warnf("gsettings set %s %s '%s' failed", str_text(&schema),
                      str_text(&key), val);
    } else {
        (*skip)++;
    }
    str_freev(&schema, &key, (Str *)NULL);
}

/* gsettings_apply -- apply the `<schema> <key> <value>` lines of file as
 * OSR_USER, skipping keys the installed version does not have (a key that
 * comes and goes between releases is a skipped line, not a failure). Comments
 * and blanks are ignored; a missing file does nothing. */
static void gsettings_apply(const char *file) {
    char *buf;
    size_t len;
    size_t pos = 0;
    Line raw;
    Str base, line;
    long set = 0, skip = 0;

    buf = slurp(file, &len);
    if (buf == NULL) return;

    str_initv(&base, &line, (Str *)NULL);
    base_of(&base, file);
    if (!osr_have_cmd(osr_gsettings())) {
        osr_warnf("gsettings not available - skipping %s", str_text(&base));
    } else {
        while (next_line(buf, len, &pos, &raw)) {
            str_reset(&line);
            trim_line(&line, raw.start, raw.len);
            if (line.len > 0 && str_text(&line)[0] != '#')
                apply_setting(str_text(&line), &set, &skip);
        }
        osr_infof("%s: %ld key(s) applied, %ld not present in this version",
                  str_text(&base), set, skip);
    }
    str_freev(&base, &line, (Str *)NULL);
    free(buf);
}

/* prefix_exec -- run every Exec= line under GTK_THEME=osr-evolution, leaving
 * the rest of the entry (icon, MIME types, actions) exactly as packaged. */
static void prefix_exec(Str *out, const char *text, size_t len) {
    size_t pos = 0;
    Line line;

    while (next_line(text, len, &pos, &line)) {
        if (line.len >= 5 && strncmp(line.start, "Exec=", 5) == 0) {
            str_addz(out, "Exec=env GTK_THEME=osr-evolution ");
            str_add(out, line.start + 5, line.len - 5);
        } else {
            str_add(out, line.start, line.len);
        }
        str_addc(out, '\n');
    }
}

/* install_launcher -- a copy of the first packaged Evolution .desktop with
 * every Exec= under GTK_THEME=osr-evolution, in apps (which XDG ranks above
 * /usr). Warns when no launcher exists. 0 when the copy could not be
 * written. */
static int install_launcher(const char *apps) {
    /* Both names the packages ship. */
    static const char *const launchers[] = {
        "/usr/share/applications/org.gnome.Evolution.desktop",
        "/usr/share/applications/evolution.desktop", NULL
    };
    Str base, body, dst;
    const char *found = NULL;
    char *entry = NULL;
    size_t i, elen = 0;
    int ok = 1;

    for (i = 0; launchers[i] != NULL && entry == NULL; i++) {
        found = launchers[i];
        if (file_exists(found)) entry = slurp(found, &elen);
    }

    if (entry == NULL) {
        /* The theme is installed either way, but nothing selects it. */
        osr_warn("no Evolution .desktop in /usr/share/applications - theme "
                 "installed but not selected (rerun this module after "
                 "installing evolution)");
    } else {
        str_initv(&base, &body, &dst, (Str *)NULL);
        base_of(&base, found);
        osr_infof("installing themed launcher: %s", str_text(&base));
        prefix_exec(&body, entry, elen);
        free(entry);
        str_addzz(&dst, apps, "/", str_text(&base), (const char *)NULL);
        ok = osr_write_user(str_text(&dst), str_text(&body));
        str_freev(&base, &body, &dst, (Str *)NULL);
    }
    return ok;
}

/* install_private_theme -- the rice's Evolution gtk.css as a private GTK theme,
 * selected by a launcher override. 1 when the theme has no gtk.css. */
static int install_private_theme(void) {
    Str theme_dir, dst, apps;
    char *argv[3];
    int ok = 1;

    /* GTK3 has no per-application CSS selector, so anything in
     * ~/.config/gtk-3.0/gtk.css would restyle every GTK app. The theme
     * imports Adwaita-dark from GTK's resource bundle and overrides on top. */
    str_initv(&theme_dir, &dst, &apps, (Str *)NULL);
    str_addzz(&theme_dir, osr_mod_home(),
              "/.local/share/themes/osr-evolution/gtk-3.0", (const char *)NULL);
    str_addzz(&dst, str_text(&theme_dir), "/gtk.css", (const char *)NULL);
    if (osr_mkdir_p(str_text(&theme_dir))
        && osr_install_theme_layer("evolution", "gtk.css", str_text(&dst))) {
        str_addzz(&apps, osr_mod_home(), "/.local/share/applications",
                  (const char *)NULL);
        ok = osr_mkdir_p(str_text(&apps));
        ok = install_launcher(str_text(&apps)) && ok;
        if (osr_have_cmd("update-desktop-database")) {
            argv[0] = (char *)"update-desktop-database";
            argv[1] = apps.p;
            argv[2] = NULL;
            (void)osr_run_user_quiet(argv);
        }
    }
    str_freev(&theme_dir, &dst, &apps, (Str *)NULL);
    return ok;
}

int osrm_evolution(void) {
    static const char *const pkgs[] = { "evolution",
                                        "evolution-data-server",
                                        "evolution-ews",
                                        "dconf",
                                        "glib2",
                                        "gsettings-desktop-schemas",
                                        NULL };
    Str path;
    char *argv[5];
    int ok;

    ok = osr_pkg_install_step("Installing Evolution", pkgs);

    /* Behaviour is dotfiles-owned, appearance rice-owned (§6). */
    str_init(&path);
    str_addzz(&path, osr_mod_dotfiles(), "/evolution/gsettings.conf",
              (const char *)NULL);
    gsettings_apply(str_text(&path));
    if (*osr_mod_theme_dir() != '\0') {
        str_setz(&path, osr_mod_theme_dir(), "/config/evolution/gsettings.conf",
                 (const char *)NULL);
        gsettings_apply(str_text(&path));
    }
    str_free(&path);

    ok = install_private_theme() && ok;

    /* Evolution registers itself as the mailto: handler only once it has
     * run; claimed now, a browser link opens the client the rice installed. */
    if (osr_have_cmd("xdg-mime")) {
        argv[0] = (char *)"xdg-mime";
        argv[1] = (char *)"default";
        argv[2] = (char *)"org.gnome.Evolution.desktop";
        argv[3] = (char *)"x-scheme-handler/mailto";
        argv[4] = NULL;
        (void)osr_run_user_quiet(argv);
    }
    return ok;
}
