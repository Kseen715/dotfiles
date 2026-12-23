/* lib/render.c -- see lib/render.h. C89, on either system: the substitution
 * is plain text work, and the scratch directory and process id it needs come
 * from lib/common.h.
 */
#include "render.h"
#include "module.h"

/* apply_rules -- append text to out with every rule applied in order, each
 * over the previous rule's output, so a value holding a `{{key}}` is still
 * rewritten by a later rule. */
static void apply_rules(Str *out, const char *text, size_t len,
                        const Rules *rules) {
    Str cur;
    Str next;
    size_t i;

    str_init(&cur);
    str_add(&cur, text, len);
    for (i = 0; i < rules->count; i++) {
        const char *from = str_text(&rules->items[i].from);
        size_t flen = rules->items[i].from.len;
        const char *p = str_text(&cur);
        size_t remaining = cur.len;

        if (flen == 0) continue;
        str_init(&next);
        while (remaining >= flen) {
            if (memcmp(p, from, flen) == 0) {
                str_add(&next, str_text(&rules->items[i].to),
                        rules->items[i].to.len);
                p += flen;
                remaining -= flen;
            } else {
                str_addc(&next, *p);
                p++;
                remaining--;
            }
        }
        str_add(&next, p, remaining);
        str_free(&cur);
        cur = next;
    }
    str_add(out, str_text(&cur), cur.len);
    str_free(&cur);
}

/* name_cmp -- strcmp over two char * array elements, for qsort. */
static int name_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* last_unfilled -- the key of the last `{{key}}` on line, length in *len;
 * NULL when there is none. {{WALLPAPER_PATH}} does not count: the wallpaper
 * layer fills it in a second pass, once there is an installed path (§6). */
static const char *last_unfilled(const char *line, size_t *len) {
    const char *p = line;
    const char *last = NULL;
    const char *name;
    const char *q;

    while ((p = strstr(p, "{{")) != NULL) {
        name = p + 2;
        q = name;
        while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')
               || (*q >= '0' && *q <= '9') || *q == '_')
            q++;
        if (q[0] == '}' && q[1] == '}' && q > name
            && !(q - name == 14 && memcmp(name, "WALLPAPER_PATH", 14) == 0)) {
            last = name;
            *len = (size_t)(q - name);
        }
        p += 2;
    }
    return last;
}

/* unfilled -- append the keys of the placeholders left in text to out,
 * sorted, unique, each followed by a space. Only the last one on a line
 * counts. */
static void unfilled(Str *out, const char *text, size_t len) {
    size_t pos = 0;
    Line line;
    Str l;
    const char *key;
    size_t key_len = 0;
    char **names = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t i;

    str_init(&l);
    while (next_line(text, len, &pos, &line)) {
        str_reset(&l);
        str_add(&l, line.start, line.len);
        key = last_unfilled(str_text(&l), &key_len);
        if (key == NULL) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            names = (char **)realloc(names, cap * sizeof(char *));
            if (names == NULL) osr_die_oom();
        }
        names[count] = (char *)malloc(key_len + 1);
        if (names[count] == NULL) osr_die_oom();
        memcpy(names[count], key, key_len);
        names[count][key_len] = '\0';
        count++;
    }
    str_free(&l);

    if (count > 1) qsort(names, count, sizeof(char *), name_cmp);
    for (i = 0; i < count; i++) {
        if (i == 0 || strcmp(names[i], names[i - 1]) != 0)
            str_addzz(out, names[i], " ", (const char *)NULL);
        free(names[i]);
    }
    free(names);
}

/* warn_unfilled -- warn about the placeholders left in the rendering of src,
 * which the theme does not define. */
static void warn_unfilled(const char *theme, const char *src, const Str *text) {
    Str left;
    Str base;

    str_initv(&left, &base, (Str *)NULL);
    unfilled(&left, str_text(text), text->len);
    if (left.len > 0) {
        base_of(&base, src);
        osr_warnf("theme '%s' defines no %s - left unsubstituted in %s", theme,
                  str_text(&left), str_text(&base));
    }
    str_freev(&left, &base, (Str *)NULL);
}

int osr_render_template(const char *src, const char *dst, const char *theme) {
    /* Over 40 lines: read, render, write, then check what is unfilled. */
    char *buf;
    size_t len;
    Str out;
    Rules rules;
    FILE *fp;
    int ok;

    buf = slurp(src, &len);
    if (buf == NULL) {
        osr_warnf("osr_render_template: template not found: %s", src);
        return 0;
    }
    if (*theme == '\0') {
        free(buf);
        osr_warnf("osr_render_template: no theme resolved");
        return 0;
    }

    osr_theme_rules(&rules, theme, NULL);
    str_init(&out);
    apply_rules(&out, buf, len, &rules);
    osr_theme_rules_free(&rules);
    free(buf);

    fp = fopen(dst, "wb");
    if (fp == NULL) {
        osr_warnf("osr_render_template: cannot write %s", dst);
        str_free(&out);
        return 0;
    }
    ok = out.len == 0 || fwrite(str_text(&out), 1, out.len, fp) == out.len;
    if (fclose(fp) != 0) ok = 0;
    if (!ok) {
        osr_warnf("osr_render_template: cannot write %s", dst);
        str_free(&out);
        return 0;
    }

    warn_unfilled(theme, src, &out);
    str_free(&out);
    return 1;
}

int osr_theme_source(Str *out, const char *app, const char *name,
                     int *is_temp) {
    const char *theme_dir = osr_mod_theme_dir();
    const char *theme = osr_mod_theme();
    Str path, tmp, base, suffix;
    int ok = 0;

    *is_temp = 0;
    str_initv(&path, &tmp, &base, &suffix, (Str *)NULL);
    if (*theme_dir != '\0') {
        str_addzz(&path, theme_dir, "/config/", app, "/", name,
                  (const char *)NULL);
        ok = file_exists(str_text(&path));
        if (ok) str_add(out, str_text(&path), path.len);
    }

    if (!ok && *theme != '\0') {
        str_setz(&path, osr_mod_dotfiles(), "/", app, "/", name, ".tmpl",
                 (const char *)NULL);
        base_of(&base, name);
        str_setz(&suffix, "-", str_text(&base), (const char *)NULL);
        ok = file_exists(str_text(&path))
             && osr_tmp_file(&tmp, "theme", str_text(&suffix));
        if (ok
            && !osr_render_template(str_text(&path), str_text(&tmp), theme)) {
            remove(str_text(&tmp));
            ok = 0;
        }
        if (ok) str_add(out, str_text(&tmp), tmp.len);
        *is_temp = ok;
    }
    str_freev(&path, &tmp, &base, &suffix, (Str *)NULL);
    return ok;
}
