/* lib/theme.c -- themes as first-class objects.
 *
 * §6a: a rice is a set of PACKAGES, a theme is a set of APPEARANCE LAYERS.
 *
 *   themes/<name>/theme.list    metadata + palette (`key: value` lines)
 *   themes/<name>/config/       the 90-* layers, one dir per app
 *   themes/<name>/wallpapers/   0..n images
 *
 *   list                    every theme name
 *   exists <name>           exit 0 when it is a real theme
 *   lines <file>            the manifest parser, one directive per line
 *   meta <name> <key>       a single-valued field (display, polarity, ...)
 *   configs <name>          the `config:` dirs, one per line
 *   color <name> <role>     one palette entry
 *   hex-dec <#rrggbb>       "r,g,b"
 *   sed <name>              the {{key}} substitution script
 *   session <name>          any | x11 | wayland
 *   rice-themes <rice>      the theme set a rice ships
 *   rice-default <rice>     the rice's own `theme:`
 *   swatch <name>           a run of truecolor blocks for the palette
 *   menu                    the numbered picker (prompt + input on /dev/tty)
 *
 * The comment rule is narrower than a rice manifest's (everything from the
 * first `#`) because a palette value IS a hash: `color: bg #2e3440` would
 * strip to nothing. A comment is therefore `#` at the start of a line, or a
 * hash with whitespace on both sides, and `#rrggbb` never has a space after
 * the hash. test/unit_c/theme_test.c states what the parser must accept and
 * refuse.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "common.h"
#include "cmds.h"
#include "config.h"
#include "module.h"

#include "render.h"

/* path_of -- "<root>/<a>/<b>[/<c>]" into out. */
static void path_of(Str *out, const char *a, const char *b, const char *c) {
    str_setz(out, osr_mod_root(), "/", a, "/", b, (const char *)NULL);
    if (c != NULL) {
        str_addc(out, '/');
        str_addz(out, c);
    }
}

/* --- the manifest parser -------------------------------------------------- */

/* strip_directive -- line as a directive into out (replaced), by these rules
 * in order; an empty result means the line holds none:
 *
 *   1. a line whose first non-blank is `#` is a comment and vanishes
 *   2. a trailing ` # comment` (whitespace, hash, whitespace) is cut off
 *   3. ...including one with nothing after it
 *   4. both ends are trimmed
 */
static void strip_directive(Str *out, const char *line, size_t len) {
    size_t i;
    size_t start = 0;
    size_t end = len;

    str_reset(out);
    /* rule 1 */
    for (i = 0; i < len && is_space(line[i]); i++) { /* scan */
    }
    if (i < len && line[i] == '#') return;

    /* rule 2 */
    for (i = 0; i + 2 < end; i++) {
        if (is_space(line[i]) && line[i + 1] == '#' && is_space(line[i + 2])) {
            end = i;
            break;
        }
    }
    /* rule 3 */
    if (end >= 2 && line[end - 1] == '#' && is_space(line[end - 2])) end -= 2;

    /* rule 4 */
    while (start < end && is_space(line[start])) start++;
    while (end > start && is_space(line[end - 1])) end--;
    str_add(out, line + start, end - start);
}

/* Directives -- a manifest's directive lines, stripped, empty ones dropped. */
typedef struct {
    Str *items;
    size_t count;
    /* last_incomplete -- the manifest's final line had no newline and survived
     * the strip. Some consumers treat that line as a `while read` loop over
     * the file would, which never runs its body for it: osr_theme_read_lines
     * and the _dec/_sgr pass of osr_theme_rules skip it, and cmd_sed's script
     * ends without a trailing newline. */
    int last_incomplete;
} Directives;

/* theme_lines -- every directive line of the manifest at path into out; free
 * with directives_free. Returns 0, out empty, when the file is not there. */
static int theme_lines(Directives *out, const char *path) {
    char *buf;
    size_t len;
    size_t pos = 0;
    Line line;
    Str stripped;
    size_t cap = 16;

    out->items = NULL;
    out->count = 0;
    out->last_incomplete = 0;
    buf = slurp(path, &len);
    if (buf == NULL) return 0;

    out->items = (Str *)calloc(cap, sizeof(Str));
    if (out->items == NULL) osr_die_oom();
    str_init(&stripped);
    while (next_line(buf, len, &pos, &line)) {
        strip_directive(&stripped, line.start, line.len);
        if (stripped.len == 0) continue;
        if (out->count == cap) {
            Str *bigger;
            cap *= 2;
            bigger = (Str *)realloc(out->items, cap * sizeof(Str));
            if (bigger == NULL) osr_die_oom();
            out->items = bigger;
        }
        str_init(&out->items[out->count]);
        str_add(&out->items[out->count], str_text(&stripped), stripped.len);
        out->count++;
        out->last_incomplete = !line.had_newline;
    }
    str_free(&stripped);
    free(buf);
    return 1;
}

/* directives_free -- free every line and empty d. */
static void directives_free(Directives *d) {
    size_t i;
    for (i = 0; i < d->count; i++) str_free(&d->items[i]);
    free(d->items);
    d->items = NULL;
    d->count = 0;
}

void osr_theme_read_lines(Str *out, const char *path) {
    Directives d;
    size_t i;
    size_t n;

    if (!theme_lines(&d, path)) return;
    n = d.count;
    if (d.last_incomplete && n > 0) n--;
    for (i = 0; i < n; i++) {
        str_add(out, str_text(&d.items[i]), d.items[i].len);
        str_addc(out, '\n');
    }
    directives_free(&d);
}

/* match_prefix -- does this directive start with "<key>:"? If so, *value
 * points at the value, whitespace skipped. Written out rather than through
 * <regex.h>, which is POSIX-only: both cores compile this unit. */
static int match_prefix(const char *directive, const char *key,
                        const char **value) {
    size_t key_len = strlen(key);

    if (strncmp(directive, key, key_len) != 0) return 0;
    if (directive[key_len] != ':') return 0;
    directive += key_len + 1;
    while (is_space(*directive)) directive++;
    *value = directive;
    return 1;
}

/* match_color_role -- the value of a `color: <role> <value>` directive, or
 * NULL when this directive is not that role's. The space after the role is
 * REQUIRED rather than optional: without it `accent` would also match the
 * `accent_red` row. */
static const char *match_color_role(const char *directive, const char *role) {
    const char *value;
    size_t role_len = strlen(role);

    if (!match_prefix(directive, "color", &value)) return NULL;
    if (strncmp(value, role, role_len) != 0) return NULL;
    value += role_len;
    if (!is_space(*value)) return NULL;
    while (is_space(*value)) value++;
    return value;
}

/* --- the readers ---------------------------------------------------------- */

void osr_theme_list(Str *out) {
    Str dir;

    str_init(&dir);
    str_addzz(&dir, osr_mod_root(), "/themes", (const char *)NULL);
    osr_list_dir(out, str_text(&dir), "theme.list", NULL);
    str_free(&dir);
}

/* cmd_list -- `theme list`: every theme name, one per line. */
static int cmd_list(void) {
    Str out;
    str_init(&out);
    osr_theme_list(&out);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* theme_list_path -- themes/<name>/theme.list into out; 1 when it exists. */
static int theme_list_path(Str *out, const char *name) {
    path_of(out, "themes", name, "theme.list");
    return file_exists(str_text(out));
}

int osr_theme_exists(const char *name) {
    Str p;
    int ok;
    str_init(&p);
    ok = (*name != '\0') && theme_list_path(&p, name);
    str_free(&p);
    return ok;
}

/* cmd_exists -- `theme exists`: exit 0 when name is a real theme. */
static int cmd_exists(const char *name) {
    return osr_theme_exists(name) ? 0 : 1;
}

/* first_value -- the value of the manifest's first "<key>:" directive,
 * appended to out. 0 when there is none or no manifest. */
static int first_value(Str *out, const char *manifest, const char *key) {
    Directives d;
    size_t i;
    int found = 0;

    if (!theme_lines(&d, manifest)) return 0;
    for (i = 0; i < d.count && !found; i++) {
        const char *v;
        if (match_prefix(str_text(&d.items[i]), key, &v)) {
            str_addz(out, v);
            found = 1;
        }
    }
    directives_free(&d);
    return found;
}

void osr_theme_meta(Str *out, const char *name, const char *key) {
    Str manifest;
    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    (void)first_value(out, str_text(&manifest), key);
    str_free(&manifest);
}

/* cmd_meta -- a single-valued field, "" when absent, no trailing newline. */
static int cmd_meta(const char *name, const char *key) {
    Str out;
    str_init(&out);
    osr_theme_meta(&out, name, key);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* split_words -- value's space-separated words appended to out, one per
 * line. */
static void split_words(Str *out, const char *value) {
    const char *p = value;
    while (*p != '\0') {
        const char *start;
        while (*p == ' ') p++;
        start = p;
        while (*p != '\0' && *p != ' ') p++;
        if (p > start) {
            str_add(out, start, (size_t)(p - start));
            str_addc(out, '\n');
        }
    }
}

void osr_theme_configs(Str *out, const char *name) {
    Str manifest;
    Directives d;
    size_t i;

    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    if (theme_lines(&d, str_text(&manifest))) {
        for (i = 0; i < d.count; i++) {
            const char *v;
            if (match_prefix(str_text(&d.items[i]), "config", &v))
                split_words(out, v);
        }
        directives_free(&d);
    }
    str_free(&manifest);
}

/* cmd_configs -- `theme configs`: osr_theme_configs to stdout. */
static int cmd_configs(const char *name) {
    Str out;
    str_init(&out);
    osr_theme_configs(&out, name);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* cmd_color -- `theme color`: the value of the theme's first `color: <role>`
 * directive, nothing when it has none. */
static int cmd_color(const char *name, const char *role) {
    Str manifest;
    Str out;
    Directives d;
    size_t i;
    int found = 0;

    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    str_init(&out);
    if (theme_lines(&d, str_text(&manifest))) {
        for (i = 0; i < d.count && !found; i++) {
            const char *value = match_color_role(str_text(&d.items[i]), role);
            if (value != NULL) {
                str_addz(&out, value);
                found = 1;
            }
        }
        directives_free(&d);
    }
    out_flush(&out);
    str_freev(&out, &manifest, (Str *)NULL);
    return 0;
}

/* hex_dec -- `#rrggbb` (the `#` optional) appended to out as decimal
 * "r<sep>g<sep>b"; missing digits read as 0. */
static void hex_dec(Str *out, const char *hex, char sep) {
    const char *h = (*hex == '#') ? hex + 1 : hex;
    int i;
    for (i = 0; i < 3; i++) {
        char pair[3];
        pair[0] = h[i * 2] != '\0' ? h[i * 2] : '0';
        pair[1] = pair[0] != '\0' && h[i * 2] != '\0' ? h[i * 2 + 1] : '0';
        pair[2] = '\0';
        if (i > 0) str_addc(out, sep);
        str_addl(out, strtol(pair, NULL, 16));
    }
}

/* cmd_hex_dec -- `theme hex-dec`: "r,g,b" to stdout. */
static int cmd_hex_dec(const char *hex) {
    Str out;
    str_init(&out);
    hex_dec(&out, hex, ',');
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* is_hex6 -- exactly six hex digits and nothing else. */
static int is_hex6(const char *s) {
    int i;
    for (i = 0; i < 6; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')
              || (c >= 'A' && c <= 'F')))
            return 0;
    }
    return s[6] == '\0';
}

/* split_color -- a `color: <role> <value>` directive into role and value
 * (both replaced). 0 when the line is not one (no value after the role),
 * which leaves it to the generic `key: value` rule. */
static int split_color(const char *directive, Str *role, Str *value) {
    const char *p = directive;
    const char *q;
    const char *start;
    if (strncmp(p, "color:", 6) != 0) return 0;
    p += 6;

    /* A role is [A-Za-z0-9_]* followed by at least one space, and that class
     * can also match NOTHING. So a role with a character outside it
     * ("NotAWord-role #123456") does not fail to match: it is read as a
     * zero-length role, and the whole rest of the line becomes the value.
     * Such a line ends up as `s|{{}}|...` in the generated script; kept
     * rather than "corrected", so that script does not change. */
    q = p;
    while (is_space(*q)) q++;
    start = q;
    while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')
           || (*q >= '0' && *q <= '9') || *q == '_')
        q++;
    if (q > start && is_space(*q)) {
        str_reset(role);
        str_add(role, start, (size_t)(q - start));
        while (is_space(*q)) q++;
        str_reset(value);
        str_addz(value, q);
        return 1;
    }
    if (is_space(*p)) { /* the zero-length role */
        q = p;
        while (is_space(*q)) q++;
        str_reset(role);
        str_reset(value);
        str_addz(value, q);
        return 1;
    }
    return 0;
}

/* generic_key -- a `key: value` directive whose key is [a-z][a-z0-9_]* into
 * key and value (both replaced), the fallback {{key}} rule. 0 when the line is
 * not one. */
static int generic_key(const char *directive, Str *key, Str *value) {
    const char *p = directive;
    const char *start = p;
    if (!(*p >= 'a' && *p <= 'z')) return 0;
    p++;
    while ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')
        p++;
    if (*p != ':') return 0;
    str_reset(key);
    str_add(key, start, (size_t)(p - start));
    p++;
    while (is_space(*p)) p++;
    str_reset(value);
    str_addz(value, p);
    return 1;
}

/* rules_add -- append the substitution {{<key_open><key_extra>}} -> value;
 * key_extra may be NULL. */
static void rules_add(Rules *r, const char *key_open, const char *key_extra,
                      const char *value, size_t value_len) {
    Rule *bigger;
    Str from;
    Str to;

    if (r->count == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 32;
        bigger = (Rule *)realloc(r->items, r->cap * sizeof(Rule));
        if (bigger == NULL) osr_die_oom();
        r->items = bigger;
    }
    str_init(&from);
    str_addzz(&from, "{{", key_open, (const char *)NULL);
    if (key_extra != NULL) str_addz(&from, key_extra);
    str_addz(&from, "}}");
    str_init(&to);
    str_add(&to, value, value_len);
    r->items[r->count].from = from;
    r->items[r->count].to = to;
    r->count++;
}

void osr_theme_rules_free(Rules *r) {
    size_t i;
    for (i = 0; i < r->count; i++) {
        str_freev(&r->items[i].from, &r->items[i].to, (Str *)NULL);
    }
    free(r->items);
    r->items = NULL;
    r->count = 0;
    r->cap = 0;
}

/* Every color role gets four spellings, because a color is written four ways
 * across the configs os-rice owns and a template must never hard-code one:
 *
 *   {{role}}      #rrggbb     GTK, Xresources, most TUIs
 *   {{role_rgb}}  rrggbb      foot, and anything CSS-adjacent that adds its
 *                             own #
 *   {{role_dec}}  r,g,b       KDE color schemes, konsole, CSS rgba()
 *   {{role_sgr}}  r;g;b       ANSI truecolor escapes
 *
 * The order is {{THEME}}, then the _dec/_sgr pair of every hash color, then
 * one rule per remaining directive. */
void osr_theme_rules(Rules *out, const char *name, int *drop_final_newline) {
    /* Over 40 lines: two ordered passes over the manifest. */
    Str manifest;
    Directives d;
    Str role;
    Str value;
    Str tmp;
    size_t i;

    out->items = NULL;
    out->count = 0;
    out->cap = 0;
    if (drop_final_newline != NULL) *drop_final_newline = 0;

    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    rules_add(out, "THEME", NULL, name, strlen(name));

    str_initv(&role, &value, &tmp, (Str *)NULL);
    if (theme_lines(&d, str_text(&manifest))) {
        for (i = 0; i < d.count; i++) {
            const char *v;
            if (i + 1 == d.count && d.last_incomplete) break;
            if (!split_color(str_text(&d.items[i]), &role, &value)) continue;
            v = str_text(&value);
            if (*v != '#' || !is_hex6(v + 1)) continue;
            str_reset(&tmp);
            hex_dec(&tmp, v, ',');
            rules_add(out, str_text(&role), "_dec", str_text(&tmp), tmp.len);
            str_reset(&tmp);
            hex_dec(&tmp, v, ';');
            rules_add(out, str_text(&role), "_sgr", str_text(&tmp), tmp.len);
        }
        for (i = 0; i < d.count; i++) {
            const char *directive = str_text(&d.items[i]);
            if (split_color(directive, &role, &value)) {
                const char *v = str_text(&value);
                if (*v == '#') {
                    rules_add(out, str_text(&role), NULL, v, strlen(v));
                    rules_add(out, str_text(&role), "_rgb", v + 1,
                              strlen(v + 1));
                } else {
                    rules_add(out, str_text(&role), NULL, v, strlen(v));
                }
                continue;
            }
            if (strncmp(directive, "config:", 7) == 0) continue;
            if (generic_key(directive, &role, &value)) {
                rules_add(out, str_text(&role), NULL, str_text(&value),
                          value.len);
            }
        }
        if (drop_final_newline != NULL) *drop_final_newline = d.last_incomplete;
        directives_free(&d);
    }
    str_freev(&tmp, &role, &value, &manifest, (Str *)NULL);
}

/* cmd_sed -- `theme sed`: the rules as a script for `sed -f`, which
 * lib/render.c applies in process. */
static int cmd_sed(const char *name) {
    Str out;
    Rules rules;
    size_t i;
    int drop_final_newline = 0;

    osr_theme_rules(&rules, name, &drop_final_newline);
    str_init(&out);
    for (i = 0; i < rules.count; i++) {
        const char *from = str_text(&rules.items[i].from);
        str_addzz(&out, "s|", from, "|", (const char *)NULL);
        str_add(&out, str_text(&rules.items[i].to), rules.items[i].to.len);
        str_addz(&out, "|g\n");
    }
    osr_theme_rules_free(&rules);

    /* sed does not add a newline to a file that ended without one, so neither
     * does the rule generated from that last line. */
    if (drop_final_newline) str_trim_trailing(&out, '\n');
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* cmd_session -- `theme session`: the theme's `session:`, any | x11 |
 * wayland, "any" when it declares none. */
static int cmd_session(const char *name) {
    Str manifest;
    Str out;
    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    str_init(&out);
    if (!first_value(&out, str_text(&manifest), "session") || out.len == 0) {
        str_reset(&out);
        str_addz(&out, "any");
    }
    out_flush(&out);
    str_freev(&out, &manifest, (Str *)NULL);
    return 0;
}

/* cmd_rice_themes -- `theme rice-themes`: a rice's `themes:` set, one per
 * line, falling back to its `theme:` when it declares no set. */
static int cmd_rice_themes(const char *rice) {
    Str manifest;
    Str value;
    Str out;

    str_init(&manifest);
    path_of(&manifest, "rices", rice, "rice.list");
    str_init(&value);
    if (!first_value(&value, str_text(&manifest), "themes") || value.len == 0) {
        str_reset(&value);
        (void)first_value(&value, str_text(&manifest), "theme");
    }
    str_init(&out);
    split_words(&out, str_text(&value));
    out_flush(&out);
    str_freev(&out, &value, &manifest, (Str *)NULL);
    return 0;
}

void osr_rice_default_theme(Str *out, const char *rice) {
    Str manifest;
    str_init(&manifest);
    path_of(&manifest, "rices", rice, "rice.list");
    (void)first_value(out, str_text(&manifest), "theme");
    str_free(&manifest);
}

/* cmd_rice_default -- `theme rice-default`: the rice's own `theme:`. */
static int cmd_rice_default(const char *rice) {
    Str out;
    str_init(&out);
    osr_rice_default_theme(&out, rice);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* --- the picker ----------------------------------------------------------- */

/* swatch_roles -- `-` is a gap, not a role: it splits the theme's own
 * surface/text/accent colors from the fixed-meaning status trio. */
static const char *const swatch_roles[] = {
    "background", "surface", "text_muted", "foreground", "accent",
    "-",          "success", "warning",    "error"
};
#define SWATCH_ROLE_COUNT (sizeof(swatch_roles) / sizeof(swatch_roles[0]))

/* swatch -- colored blocks for a theme's palette, appended to out. Truecolor
 * (48;2;r;g;b) on purpose, never the 0-15 indices: an indexed color is
 * repainted by whatever palette the terminal wears, and every theme would
 * look the same. */
static void swatch(Str *out, const char *name) {
    Str manifest;
    Directives d;
    size_t i, j;

    str_init(&manifest);
    path_of(&manifest, "themes", name, "theme.list");
    (void)theme_lines(&d, str_text(&manifest));
    for (i = 0; i < SWATCH_ROLE_COUNT; i++) {
        const char *v = NULL;

        if (strcmp(swatch_roles[i], "-") == 0) {
            str_addz(out, "\033[0m  ");
            continue;
        }
        for (j = 0; j < d.count && v == NULL; j++)
            v = match_color_role(str_text(&d.items[j]), swatch_roles[i]);
        if (v == NULL || strlen(v) != 7 || v[0] != '#') continue;
        str_addz(out, "\033[48;2;");
        hex_dec(out, v, ';');
        str_addz(out, "m    ");
    }
    str_addz(out, "\033[0m");
    directives_free(&d);
    str_free(&manifest);
}

/* cmd_swatch -- `theme swatch`: the palette blocks to stdout. */
static int cmd_swatch(const char *name) {
    Str out;
    str_init(&out);
    swatch(&out, name);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* theme_names -- every theme name as a malloc'd vector of malloc'd strings,
 * its length in *count; free each, then the vector. */
static char **theme_names(size_t *count) {
    Str names;
    char **items = NULL;
    size_t cap = 0;
    size_t pos = 0;
    Line line;

    *count = 0;
    str_init(&names);
    osr_theme_list(&names);
    while (next_line(str_text(&names), names.len, &pos, &line)) {
        if (line.len == 0) continue;
        if (*count == cap) {
            cap = cap ? cap * 2 : 8;
            items = (char **)realloc(items, cap * sizeof(char *));
            if (items == NULL) osr_die_oom();
        }
        items[*count] = (char *)malloc(line.len + 1);
        if (items[*count] == NULL) osr_die_oom();
        memcpy(items[*count], line.start, line.len);
        items[*count][line.len] = '\0';
        (*count)++;
    }
    str_free(&names);
    return items;
}

/* menu_prompt -- the numbered list, each name padded to 12 columns and
 * followed by its swatch, then the question, appended to out. */
static void menu_prompt(Str *out, char **items, size_t count,
                        const char *dflt) {
    size_t i;

    str_addz(out, "Select a theme:\n");
    for (i = 0; i < count; i++) {
        char num[32];
        size_t pad;
        sprintf(num, "  %lu) ", (unsigned long)(i + 1));
        str_addzz(out, num, items[i], (const char *)NULL);
        for (pad = strlen(items[i]); pad < 12; pad++) str_addc(out, ' ');
        str_addc(out, ' ');
        swatch(out, items[i]);
        str_addc(out, '\n');
    }
    str_addzz(out, "Enter number [default ", dflt, "]: ", (const char *)NULL);
}

/* parse_pick -- the 1-based pick an answer names, 0 when it is not all
 * digits or out of 1..count. */
static long parse_pick(const char *answer, size_t count) {
    const char *p;
    long pick;

    if (*answer == '\0') return 0;
    for (p = answer; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    pick = strtol(answer, NULL, 10);
    return (pick >= 1 && pick <= (long)count) ? pick : 0;
}

void osr_theme_menu(Str *out) {
    Str prompt;
    char **items;
    size_t count;
    FILE *tty;
    FILE *tty_out;
    const char *dflt = env_str("OSR_DEFAULT_THEME", "xin");
    char answer[128];
    long pick;
    size_t i;

    items = theme_names(&count);
    if (count == 0) {
        str_addz(out, dflt);
        free(items);
        return;
    }

    tty = osr_tty_open(&tty_out);
    str_init(&prompt);
    menu_prompt(&prompt, items, count, dflt);
    if (tty_out != NULL) {
        fwrite(str_text(&prompt), 1, prompt.len, tty_out);
        fflush(tty_out);
    }
    str_free(&prompt);

    answer[0] = '\0';
    if (tty == NULL || fgets(answer, (int)sizeof(answer), tty) == NULL)
        answer[0] = '\0';
    if (tty_out != NULL && tty_out != tty) fclose(tty_out);
    if (tty != NULL) fclose(tty);
    answer[strcspn(answer, "\r\n")] = '\0';

    pick = parse_pick(answer, count);
    str_addz(out, pick > 0 ? items[pick - 1] : dflt);
    for (i = 0; i < count; i++) free(items[i]);
    free(items);
}

/* cmd_menu -- `theme menu`: the picked theme's name to stdout. */
static int cmd_menu(void) {
    Str out;
    str_init(&out);
    osr_theme_menu(&out);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* --- the run's theme, exported to every child ---------------------------- */

void osr_resolve_theme(const char *want) {
    Str pick, dir;

    str_initv(&pick, &dir, (Str *)NULL);
    if (want != NULL && *want != '\0') {
        if (!osr_theme_exists(want))
            osr_die("no such theme: '%s' (see: osr themes)", want);
        str_addz(&pick, want);
    } else if (osr_interactive()) {
        osr_theme_menu(&pick);
    } else {
        str_addz(&pick, env_str("OSR_DEFAULT_THEME", "xin"));
        osr_infof("no interactive terminal - using default theme '%s'",
                  str_text(&pick));
    }

    str_addzz(&dir, osr_mod_root(), "/themes/", str_text(&pick),
              (const char *)NULL);
    osr_setenv("OSR_THEME", str_text(&pick));
    osr_setenv("OSR_THEME_DIR", str_text(&dir));
    osr_infof("theme: %s", str_text(&pick));
    str_freev(&pick, &dir, (Str *)NULL);
}

void osr_unset_theme(void) {
    osr_setenv("OSR_THEME", "");
    osr_setenv("OSR_THEME_DIR", "");
}

/* A module-owned layer is installed by its module, not here. */
int osr_apply_theme_configs(void) {
    const char *theme = env_str("OSR_THEME", "");
    Str list;
    size_t pos = 0;
    Line line;
    int ok = 1;

    if (*theme == '\0') return 1;
    str_init(&list);
    osr_theme_configs(&list, theme);
    while (next_line(str_text(&list), list.len, &pos, &line)) {
        Str name;
        if (line.len == 0) continue;
        str_init(&name);
        str_add(&name, line.start, line.len);
        ok = osr_apply_config(str_text(&name)) && ok;
        str_free(&name);
    }
    str_free(&list);
    return ok;
}

/* usage -- the `osr theme` help, to stderr. Returns 2. */
static int usage(void) {
    fputs("usage: osr theme <subcommand> [args]\n\n", stderr);
    fputs("  list | exists <name> | session <name>\n", stderr);
    fputs("  lines <file>            the manifest parser's output\n", stderr);
    fputs("  meta <name> <key> | color <name> <role> | configs <name>\n",
          stderr);
    fputs("  hex-dec <#rrggbb> | sed <name> | swatch <name>\n", stderr);
    fputs("  rice-themes <rice> | rice-default <rice>\n", stderr);
    fputs("  menu                    the numbered picker, on /dev/tty\n",
          stderr);
    return 2;
}

int osr_theme_main(int argc, char **argv) {
    if (argc < 2) return usage();

    if (strcmp(argv[1], "list") == 0 && argc == 2) return cmd_list();
    if (strcmp(argv[1], "exists") == 0 && argc == 3) return cmd_exists(argv[2]);
    if (strcmp(argv[1], "lines") == 0 && argc == 3) {
        Directives d;
        Str out;
        size_t i;
        str_init(&out);
        if (theme_lines(&d, argv[2])) {
            for (i = 0; i < d.count; i++) {
                str_add(&out, str_text(&d.items[i]), d.items[i].len);
                str_addc(&out, '\n');
            }
            directives_free(&d);
        }
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "meta") == 0 && argc == 4)
        return cmd_meta(argv[2], argv[3]);
    if (strcmp(argv[1], "configs") == 0 && argc == 3)
        return cmd_configs(argv[2]);
    if (strcmp(argv[1], "color") == 0 && argc == 4)
        return cmd_color(argv[2], argv[3]);
    if (strcmp(argv[1], "hex-dec") == 0 && argc == 3)
        return cmd_hex_dec(argv[2]);
    if (strcmp(argv[1], "sed") == 0 && argc == 3) return cmd_sed(argv[2]);
    if (strcmp(argv[1], "session") == 0 && argc == 3)
        return cmd_session(argv[2]);
    if (strcmp(argv[1], "rice-themes") == 0 && argc == 3)
        return cmd_rice_themes(argv[2]);
    if (strcmp(argv[1], "rice-default") == 0 && argc == 3)
        return cmd_rice_default(argv[2]);
    if (strcmp(argv[1], "swatch") == 0 && argc == 3) return cmd_swatch(argv[2]);
    if (strcmp(argv[1], "menu") == 0 && argc == 2) return cmd_menu();
    return usage();
}
