/* lib/config.c -- layering, composing, version-adapting and the wallpaper.
 * See lib/config.h.
 *
 * Two shapes repeat here:
 *
 *   - a file is TRANSFORMED by a line filter, written to a temporary, and
 *     installed with osr_install_file, which carries the once-only .bak and
 *     the content-equal skip (§2): foot's section names, alacritty's
 *     [general], starship's palette table.
 *   - a file is OWNED only in part (.zshrc, .xprofile): compose the whole
 *     file in memory, write it back as the riced user.
 *
 * Every write goes through the user's identity, never this process's: a module
 * run under sudo must not leave a root-owned dotfile behind.
 *
 * C89 + POSIX.
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
/* MSVC declares dup/dup2/close only under their underscored names; the
 * aliases keep the stdout shuffle in quiet_record_and_paint readable. */
#include <io.h>
#define dup   _dup
#define dup2  _dup2
#define close _close
#endif
#include <sys/stat.h>
#ifndef _WIN32
#include <glob.h>
#endif

#include "config.h"
#include "build.h"
#include "cmds.h"
#include "gnome.h"
#include "module.h"

/* --- local plumbing ------------------------------------------------------ */

/* tmp_path -- out set to "<osr_tmpdir>/<stem><pid><suffix>", so a leftover
 * from a killed run is recognizable as os-rice's. */
static void tmp_path(Str *out, const char *stem, const char *suffix) {
    str_setz(out, osr_tmpdir(), "/", stem, (const char *)NULL);
    str_addl(out, osr_pid());
    str_addz(out, suffix);
}

/* dir_of -- out set to `dirname path`: "." without a slash, "/" for a file
 * at the root. */
static void dir_of(Str *out, const char *path) {
    const char *slash = strrchr(path, '/');
    str_reset(out);
    if (slash == NULL) {
        str_addc(out, '.');
        return;
    }
    if (slash == path) {
        str_addc(out, '/');
        return;
    }
    str_add(out, path, (size_t)(slash - path));
}

/* write_file -- len bytes of text to a path this process owns (a temporary;
 * the installed copy is made as the user). Returns 1 on success. */
static int write_file(const char *path, const char *text, size_t len) {
    FILE *f = fopen(path, "wb");
    int ok;
    if (f == NULL) return 0;
    ok = len == 0 || fwrite(text, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* mkdir_parent -- create path's directory as the riced user. */
static void mkdir_parent(const char *path) {
    Str dir;
    str_init(&dir);
    dir_of(&dir, path);
    osr_mkdir_p(str_text(&dir));
    str_free(&dir);
}

/* install_transformed -- install text at dst through a temporary named after
 * stem and suffix and osr_install_file, so it gets the once-only .bak and the
 * content-equal skip. Dies when the temporary cannot be written. */
static int install_transformed(const char *stem, const char *suffix,
                               const Str *text, const char *dst) {
    Str tmp;
    int ok;

    str_init(&tmp);
    tmp_path(&tmp, stem, suffix);
    if (!write_file(str_text(&tmp), str_text(text), text->len))
        osr_die("could not write %s", str_text(&tmp));
    ok = osr_install_file(str_text(&tmp), dst);
    remove(str_text(&tmp));
    str_free(&tmp);
    return ok;
}

/* read_or_die -- slurp a source file that must be there (the caller frees);
 * dies naming what when it cannot be read. */
static char *read_or_die(const char *path, size_t *len, const char *what) {
    char *buf = slurp(path, len);
    if (buf == NULL) osr_die("%s: not found: %s", what, path);
    return buf;
}

/* tool_version -- out set to the first line of `<tool> --version`, "" when
 * the tool is not on PATH. The parsing differs per tool. */
static void tool_version(Str *out, const char *tool) {
    Str raw;
    char *argv[3];
    size_t pos = 0;
    Line l;

    str_reset(out);
    if (!osr_have_cmd(tool)) return;
    str_init(&raw);
    argv[0] = (char *)tool;
    argv[1] = (char *)"--version";
    argv[2] = NULL;
    (void)osr_run_capture(argv, &raw);
    if (next_line(str_text(&raw), raw.len, &pos, &l))
        str_add(out, l.start, l.len);
    str_free(&raw);
}

/* line_is -- 1 when the line equals text exactly. */
static int line_is(const Line *l, const char *text) {
    size_t n = strlen(text);
    return l->len == n && memcmp(l->start, text, n) == 0;
}

/* write_as_user -- len bytes of text into path as the riced user: written to
 * a temporary this process owns, then copied with osr_cp. Returns 1 on
 * success. */
static int write_as_user(const char *path, const char *text, size_t len) {
    Str tmp;
    int ok;

    str_init(&tmp);
    tmp_path(&tmp, "osr-write-", "");
    ok = write_file(str_text(&tmp), text, len)
         && osr_cp(str_text(&tmp), path, 0);
    remove(str_text(&tmp));
    str_free(&tmp);
    return ok;
}

/* --- seeded layers ------------------------------------------------------- */

int osr_seed_once(const char *src, const char *dst) {
    if (osr_path_taken(dst)) { /* a dangling symlink is taken too */
        osr_infof("keeping existing %s (seeded once)", dst);
        return 1;
    }
    mkdir_parent(dst);
    return osr_cp(src, dst, 0);
}

int osr_seed_empty(const char *dst) {
    char *argv[3];

    if (osr_path_taken(dst)) return 1;
    mkdir_parent(dst);
    argv[0] = (char *)"touch";
    argv[1] = (char *)dst;
    argv[2] = NULL;
    return osr_run_user(argv) == 0;
}

/* --- owned blocks -------------------------------------------------------- */

/* keep_outside -- append each line of buf outside every begin..end region,
 * markers included, to out with its newline. */
static void keep_outside(Str *out, const char *buf, size_t len,
                         const char *begin, const char *end) {
    size_t pos = 0;
    Line line;
    int skip = 0;

    while (next_line(buf, len, &pos, &line)) {
        if (line_is(&line, begin)) {
            skip = 1;
            continue;
        }
        if (line_is(&line, end)) {
            skip = 0;
            continue;
        }
        if (!skip) {
            str_add(out, line.start, line.len);
            str_addc(out, '\n');
        }
    }
}

void osr_compose_block(Str *out, const char *path, const char *name,
                       const char *body) {
    Str begin, end, text;
    char *buf;
    size_t len, i;
    int has_marker = 0;

    str_initv(&begin, &end, &text, (Str *)NULL);
    str_addzz(&begin, "# >>> os-rice:", name, " >>>", (const char *)NULL);
    str_addzz(&end, "# <<< os-rice:", name, " <<<", (const char *)NULL);

    buf = slurp(path, &len);
    if (buf != NULL) {
        /* A substring search, not keep_outside's exact-line test: the two
         * disagree on a file whose last line had no newline when the block
         * was first appended, and files on disk were written with this pair. */
        for (i = 0; i + begin.len <= len && !has_marker; i++)
            has_marker = memcmp(buf + i, str_text(&begin), begin.len) == 0;
        if (has_marker) {
            keep_outside(out, buf, len, str_text(&begin), str_text(&end));
        } else {
            str_add(out, buf, len);
            /* Else the marker welds onto the user's last line, and the next
             * run does not find its block and appends a second one. */
            if (len > 0 && buf[len - 1] != '\n') str_addc(out, '\n');
        }
        free(buf);
    }

    /* Exactly one newline after the body, whatever it ended with. */
    str_addz(&text, body);
    str_trim_trailing(&text, '\n');
    str_addzz(out, str_text(&begin), "\n", str_text(&text), "\n",
              str_text(&end), "\n", (const char *)NULL);

    str_freev(&text, &begin, &end, (Str *)NULL);
}

int osr_ensure_block(const char *path, const char *name, const char *body) {
    Str out;
    int ok;

    mkdir_parent(path);
    str_init(&out);
    osr_compose_block(&out, path, name, body);
    ok = write_as_user(path, str_text(&out), out.len);
    str_free(&out);
    return ok;
}

/* loader_body -- out set to the two-line loader both drop-in dirs get: source
 * every dir/<*glob_suffix> in lexical order, then unset the loop variable.
 * dir is expanded now, `$_f` by the shell at login. */
static void loader_body(Str *out, const char *dir, const char *glob_suffix) {
    str_setz(out, "for _f in \"", dir, (const char *)NULL);
    str_addz(out, "\"/*");
    str_addzz(out, glob_suffix,
              "; do [ -r \"$_f\" ] && . \"$_f\"; done\nunset _f\n",
              (const char *)NULL);
}

int osr_install_zsh_loader(const char *rc_dir, const char *zshrc) {
    Str body;
    int ok;
    str_init(&body);
    loader_body(&body, rc_dir, ".zsh");
    ok = osr_ensure_block(zshrc, "loader", str_text(&body));
    str_free(&body);
    return ok;
}

int osr_install_zsh_zshenv(const char *zshenv) {
    /* Debian and Ubuntu's /etc/zsh/zshrc runs compinit before ~/.zshrc, and
     * oh-my-zsh runs it again (~82 ms). skip_global_compinit is their
     * documented opt-out; elsewhere it is an unused assignment. */
    return osr_ensure_block(zshenv, "zshenv", "skip_global_compinit=1\n");
}

int osr_install_xprofile_loader(const char *dir, const char *xprofile) {
    Str body;
    int ok;
    str_init(&body);
    loader_body(&body, dir, ".sh");
    ok = osr_ensure_block(xprofile, "xprofile-loader", str_text(&body));
    str_free(&body);
    return ok;
}

/* --- composed configs ---------------------------------------------------- */

/* PY_MERGE -- the merge stays in python3: json.dump's key order, two-space
 * indent and ensure_ascii=False are the output contract, and a C rewrite
 * would only differ from the installed files. */
static const char PY_MERGE[] =
    "import json, sys\n"
    "base = json.load(open(sys.argv[1]))\n"
    "base.update(json.load(open(sys.argv[2])))\n"
    "out = open(sys.argv[3], \"w\")\n"
    "json.dump(base, out, indent=2, ensure_ascii=False)\n"
    "out.write(\"\\n\")\n";

/* py_merge -- run PY_MERGE over base and frag, leaving the merged JSON in
 * out_path. Returns 1 when python3 exited 0. The script is a temporary named
 * on the command line, not fed on stdin, so a failing command can be rerun
 * by hand. */
static int py_merge(const char *base, const char *frag, const char *out_path) {
    Str script;
    char *argv[6];
    FILE *fp;
    int rc;

    str_init(&script);
    tmp_path(&script, "osr-json-merge-", ".py");

    fp = fopen(str_text(&script), "wb");
    if (fp == NULL) {
        str_free(&script);
        return 0;
    }
    fwrite(PY_MERGE, 1, sizeof(PY_MERGE) - 1, fp);
    fclose(fp);

    argv[0] = (char *)"python3";
    argv[1] = script.p;
    argv[2] = (char *)base;
    argv[3] = (char *)frag;
    argv[4] = (char *)out_path;
    argv[5] = NULL;
    rc = osr_run_quiet(argv);

    remove(str_text(&script));
    str_free(&script);
    return rc == 0;
}

int osr_compose_json_config(const char *base, const char *frag,
                            const char *dst) {
    Str tmp, name;
    int have_frag = file_exists(frag);
    int have_py = osr_have_cmd("python3");
    int ok;

    if (!file_exists(base))
        osr_die("compose_json_config: base not found: %s", base);

    str_init(&name);
    base_of(&name, dst);
    if (!have_frag || !have_py) {
        if (!have_frag)
            osr_infof("no rice fragment for %s - installing the base",
                      str_text(&name));
        if (!have_py)
            osr_warnf(
                "python3 not available - installing %s without the rice theme",
                str_text(&name));
        str_free(&name);
        return osr_install_file(base, dst);
    }
    str_free(&name);

    str_init(&tmp);
    tmp_path(&tmp, "osr-json-", ".json");
    if (!py_merge(base, frag, str_text(&tmp))) {
        remove(str_text(&tmp));
        str_free(&tmp);
        osr_die("compose_json_config: merging %s into %s failed", frag, base);
    }
    ok = osr_install_file(str_text(&tmp), dst);
    remove(str_text(&tmp));
    str_free(&tmp);
    return ok;
}

int osr_compose_starship_config(const char *base, const char *frag,
                                const char *dst) {
    Str out;
    char *bbuf, *fbuf;
    size_t blen, flen, pos = 0;
    Line line;
    int ok;

    bbuf = read_or_die(base, &blen, "compose_starship_config: base");
    fbuf = slurp(frag, &flen);
    if (fbuf == NULL) {
        free(bbuf);
        osr_die("compose_starship_config: palette not found: %s", frag);
    }

    str_init(&out);
    while (next_line(bbuf, blen, &pos, &line)) {
        /* A prefix match: a comment may follow the header. */
        if (line.len >= 16 && memcmp(line.start, "[palettes.theme]", 16) == 0)
            break;
        str_add(&out, line.start, line.len);
        str_addc(&out, '\n');
    }
    str_add(&out, fbuf, flen);
    free(bbuf);
    free(fbuf);

    ok = install_transformed("osr-starship-", ".toml", &out, dst);
    str_free(&out);
    return ok;
}

/* --- configs adapted to the installed app -------------------------------- */

/* foot_knows_theme_sections -- 1 when the installed foot understands
 * [colors-dark] (foot >= 1.26). An absent or unparseable foot answers no,
 * which is the safe direction: [colors] is accepted by every version. */
static int foot_knows_theme_sections(void) {
    Str ver;
    const char *p;
    long maj, min;
    int ok = 0;

    str_init(&ver);
    tool_version(&ver, "foot");
    p = str_text(&ver);
    if (strncmp(p, "foot version: ", 14) == 0) {
        p += 14;
        if (*p >= '0' && *p <= '9') {
            maj = atol(p);
            while (*p >= '0' && *p <= '9') p++;
            min = *p == '.' ? atol(p + 1) : 0;
            ok = maj > 1 || (maj == 1 && min >= 26);
        }
    }
    str_free(&ver);
    return ok;
}

int osr_install_foot_palette(const char *src, const char *dst) {
    Str out;
    char *buf;
    size_t len, pos = 0;
    Line line;
    int ok;

    if (foot_knows_theme_sections()) return osr_install_file(src, dst);

    buf = read_or_die(src, &len, "install_foot_palette: source");
    str_init(&out);
    while (next_line(buf, len, &pos, &line)) {
        if (line_is(&line, "[colors-dark]"))
            str_addz(&out, "[colors]");
        else if (line_is(&line, "[colors-light]"))
            str_addz(&out, "[colors2]");
        else
            str_add(&out, line.start, line.len);
        str_addc(&out, '\n');
    }
    free(buf);
    ok = install_transformed("osr-foot-colors-", ".ini", &out, dst);
    str_free(&out);
    return ok;
}

/* alacritty_ver -- the installed Alacritty's version into *maj and *min.
 * Returns 0, leaving them alone, when there is none on PATH or the line does
 * not parse. */
static int alacritty_ver(long *maj, long *min) {
    Str ver;
    const char *p;
    int ok = 0;

    str_init(&ver);
    tool_version(&ver, "alacritty");
    p = str_text(&ver);
    if (strncmp(p, "alacritty ", 10) == 0) {
        p += 10;
        if (*p >= '0' && *p <= '9') {
            *maj = atol(p);
            while (*p >= '0' && *p <= '9') p++;
            if (*p == '.' && p[1] >= '0' && p[1] <= '9') {
                *min = atol(p + 1);
                ok = 1;
            }
        }
    }
    str_free(&ver);
    return ok;
}

int osr_install_alacritty_config(const char *src, const char *dst) {
    Str out;
    char *buf;
    size_t len, pos = 0;
    Line line;
    long maj = 0, min = 0;
    int ok;

    /* No parseable version (not installed yet, or a future scheme): assume
     * current. A stray [general] only costs the palette on 0.13; guessing
     * "old" would cost it on every modern build instead. */
    if (!alacritty_ver(&maj, &min)) return osr_install_file(src, dst);

    if (maj == 0 && min < 13) {
        /* Below 0.13 the config is YAML and this file is ignored: say so. */
        osr_warnf(
            "alacritty %ld.%ld predates the TOML config (0.13) - it reads alacritty.yml and will ignore %s",
            maj, min, dst);
    }
    if (maj > 0 || min >= 14) return osr_install_file(src, dst);

    buf = read_or_die(src, &len, "install_alacritty_config: source");
    str_init(&out);
    while (next_line(buf, len, &pos, &line)) {
        if (line_is(&line, "[general]")) continue;
        str_add(&out, line.start, line.len);
        str_addc(&out, '\n');
    }
    free(buf);
    ok = install_transformed("osr-alacritty-", ".toml", &out, dst);
    str_free(&out);
    return ok;
}

/* --- whole directories --------------------------------------------------- */

int osr_apply_config(const char *name) {
    Str src, dst;
    char *argv[5];
    int ok;

    str_initv(&src, &dst, (Str *)NULL);
    str_addzz(&src, osr_mod_theme_dir(), "/config/", name, (const char *)NULL);
    if (!dir_exists(str_text(&src))) {
        osr_warnf("config '%s' not found in theme (%s) - skipping", name,
                  str_text(&src));
        str_freev(&src, &dst, (Str *)NULL);
        return 1;
    }
    str_addzz(&dst, osr_mod_home(), "/.config/", name, (const char *)NULL);
    osr_infof("applying config: %s -> %s", name, str_text(&dst));
    osr_mkdir_p(str_text(&dst));
    /* Trailing /. and /: the contents are copied, so a rerun does not nest
     * the directory inside itself. */
    str_addz(&src, "/.");
    str_addc(&dst, '/');
    argv[0] = (char *)"cp";
    argv[1] = (char *)"-rf";
    argv[2] = src.p;
    argv[3] = dst.p;
    argv[4] = NULL;
    ok = osr_run_user(argv) == 0;
    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}

/* --- Mozilla profiles ---------------------------------------------------- */

/* add_profile -- append path and a newline to out when it is a directory
 * (not, say, a profiles.ini row for a deleted profile). */
static void add_profile(Str *out, const char *path) {
    if (!dir_exists(path)) return;
    str_addzz(out, path, "\n", (const char *)NULL);
}

/* glob_profiles -- append every entry of root matching the `*`-only glob
 * pattern that is a directory: the fallback for a profile created before
 * profiles.ini was written. */
static void glob_profiles(Str *out, const char *root, const char *pattern) {
    Str names;
    size_t pos = 0;
    Line line;

    str_init(&names);
    osr_list_dir(&names, root, NULL, NULL);
    while (next_line(str_text(&names), names.len, &pos, &line)) {
        Str name, full;
        str_init(&name);
        str_add(&name, line.start, line.len);
        if (osr_glob_match(pattern, str_text(&name))) {
            str_init(&full);
            str_addzz(&full, root, "/", (const char *)NULL);
            str_add(&full, str_text(&name), name.len);
            add_profile(out, str_text(&full));
            str_free(&full);
        }
        str_free(&name);
    }
    str_free(&names);
}

void osr_mozilla_profiles(Str *out, const char *root) {
    Str ini;
    char *buf;
    size_t len, pos = 0;
    Line line;

    if (!dir_exists(root)) return;

    str_init(&ini);
    str_addzz(&ini, root, "/profiles.ini", (const char *)NULL);
    buf = slurp(str_text(&ini), &len);
    str_free(&ini);
    if (buf == NULL) {
        glob_profiles(out, root, "*.default*");
        glob_profiles(out, root, "*.dev-edition*");
        return;
    }

    /* Path= is relative to the root unless the value is absolute. */
    while (next_line(buf, len, &pos, &line)) {
        const char *p = line.start;
        size_t n = line.len;
        Str path;

        while (n > 0 && is_space(*p)) {
            p++;
            n--;
        }
        if (n < 5 || memcmp(p, "Path=", 5) != 0) continue;
        p += 5;
        n -= 5;
        if (n == 0) continue;

        str_init(&path);
        if (*p != '/') str_addzz(&path, root, "/", (const char *)NULL);
        str_add(&path, p, n);
        add_profile(out, str_text(&path));
        str_free(&path);
    }
    free(buf);
}

/* install_profile_layer -- user_js as dir/user.js and user_chrome as
 * dir/chrome/userChrome.css, each only when given and present. */
static void install_profile_layer(const char *dir, const char *user_js,
                                  const char *user_chrome) {
    Str dst;

    str_init(&dst);
    if (user_js != NULL && *user_js != '\0' && file_exists(user_js)) {
        str_setz(&dst, dir, "/user.js", (const char *)NULL);
        osr_install_layer(user_js, str_text(&dst));
    }
    if (user_chrome != NULL && *user_chrome != '\0'
        && file_exists(user_chrome)) {
        str_setz(&dst, dir, "/chrome", (const char *)NULL);
        osr_mkdir_p(str_text(&dst));
        str_addz(&dst, "/userChrome.css");
        osr_install_layer(user_chrome, str_text(&dst));
    }
    str_free(&dst);
}

int osr_install_mozilla_layer(const char *root, const char *user_js,
                              const char *user_chrome) {
    Str profiles, dir;
    size_t pos = 0;
    Line line;
    long n = 0;

    str_initv(&profiles, &dir, (Str *)NULL);
    osr_mozilla_profiles(&profiles, root);
    while (next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        if (line.len == 0) continue;
        n++;
        str_reset(&dir);
        str_add(&dir, line.start, line.len);
        install_profile_layer(str_text(&dir), user_js, user_chrome);
    }
    str_freev(&profiles, &dir, (Str *)NULL);

    if (n == 0) {
        osr_warnf(
            "no profile under %s yet - launch the app once, then rerun this module",
            root);
    } else {
        osr_infof("applied Mozilla layer to %ld profile(s) under %s", n, root);
    }
    return 1;
}

/* --- .desktop launcher switches ------------------------------------------ */
#ifndef _WIN32

/* OSR_FLAGS_KEY -- the prefix of `X-OSR-Flags-<id>=<switches>`, the key under
 * which the user copy records each caller's switches: Exec= cannot say whose
 * a switch is, so without it a rerun could not drop one its caller no longer
 * wants while keeping another module's. */
#define OSR_FLAGS_KEY "X-OSR-Flags-"

/* stamp_exec -- append text to out with flags inserted straight after the
 * binary in every Exec= line ([Desktop Action] entries included), so before
 * the %U field code, and keys added right after the [Desktop Entry] header. */
static void stamp_exec(Str *out, const char *text, size_t len,
                       const char *flags, const char *keys) {
    size_t pos = 0;
    Line line;

    while (next_line(text, len, &pos, &line)) {
        if (line.len >= 5 && strncmp(line.start, "Exec=", 5) == 0) {
            size_t i = 5;
            while (i < line.len && line.start[i] != ' ') i++;
            str_add(out, line.start, i);
            str_addc(out, ' ');
            str_addz(out, flags);
            str_add(out, line.start + i, line.len - i);
        } else {
            str_add(out, line.start, line.len);
        }
        str_addc(out, '\n');
        /* [Desktop Entry] comes first in a .desktop file, so right after its
         * header is inside it whatever [Desktop Action] blocks follow. */
        if (line.len == 15 && memcmp(line.start, "[Desktop Entry]", 15) == 0)
            str_addz(out, keys);
    }
}

/* flags_line_id -- if the line is `X-OSR-Flags-<id>=<list>`, point *id at the
 * id and *val, *val_len at the list and return the id's length; else 0. */
static size_t flags_line_id(const Line *line, const char **id, const char **val,
                            size_t *val_len) {
    size_t pre = sizeof(OSR_FLAGS_KEY) - 1;
    size_t i;

    if (line->len <= pre || memcmp(line->start, OSR_FLAGS_KEY, pre) != 0)
        return 0;
    for (i = pre; i < line->len; i++) {
        if (line->start[i] != '=') continue;
        if (i == pre) return 0; /* no id between - and = */
        *id = line->start + pre;
        *val = line->start + i + 1;
        *val_len = line->len - i - 1;
        return i - pre;
    }
    return 0;
}

/* merge_flag_keys -- from the user copy old (NULL: none), append every other
 * caller's switches to merged and its key line to keys, with this caller's
 * id and flags at their sorted place: an order that depended on which module
 * ran last would make two of them rewrite the file forever. */
static void merge_flag_keys(Str *merged, Str *keys, const char *old,
                            size_t olen, const char *id, const char *flags) {
    size_t pos = 0;
    Line line;
    const char *kid, *val;
    size_t klen, vlen;
    int placed = 0;

    while (old != NULL && next_line(old, olen, &pos, &line)) {
        klen = flags_line_id(&line, &kid, &val, &vlen);
        if (klen == 0) continue;
        if (klen == strlen(id) && memcmp(kid, id, klen) == 0)
            continue; /* ours: replaced below */
        if (!placed && strncmp(kid, id, klen) > 0) {
            placed = 1;
            str_addzz(merged, flags, " ", (const char *)NULL);
            str_addzz(keys, OSR_FLAGS_KEY, id, "=", flags, "\n",
                      (const char *)NULL);
        }
        str_add(merged, val, vlen);
        str_addc(merged, ' ');
        str_add(keys, line.start, line.len);
        str_addc(keys, '\n');
    }
    if (!placed) {
        str_addz(merged, flags);
        str_addzz(keys, OSR_FLAGS_KEY, id, "=", flags, "\n",
                  (const char *)NULL);
    } else {
        str_trim_trailing(merged, ' '); /* no ` %U` gap */
    }
}

/* stamp_launcher -- rebuild apps/<basename of sys_path>, the user copy of the
 * vendor launcher sys_path, with every caller's switches stamped in and this
 * caller's set to flags. Writes only when the result differs. Returns 0 when
 * the vendor file cannot be read. */
static int stamp_launcher(const char *sys_path, const char *apps,
                          const char *id, const char *flags) {
    Str base, dst, merged, keys, body;
    char *sys, *old = NULL;
    size_t slen, olen = 0;

    /* Always rebuilt from the vendor's file, never from the copy, so a switch
     * dropped from a caller's list disappears with it. */
    sys = slurp(sys_path, &slen);
    if (sys == NULL) return 0;

    str_initv(&base, &dst, &merged, &keys, &body, (Str *)NULL);
    base_of(&base, sys_path);
    str_setz(&dst, apps, "/", str_text(&base), (const char *)NULL);
    if (file_exists(str_text(&dst))) old = slurp(str_text(&dst), &olen);

    merge_flag_keys(&merged, &keys, old, olen, id, flags);
    stamp_exec(&body, sys, slen, str_text(&merged), str_text(&keys));
    /* Byte-identical output is a rerun: leave the mtime be. */
    if (old == NULL || olen != body.len
        || memcmp(old, str_text(&body), olen) != 0) {
        osr_infof("stamping launcher switches into %s", str_text(&base));
        osr_write_user(str_text(&dst), str_text(&body));
    }

    free(sys);
    free(old);
    str_freev(&base, &dst, &merged, &keys, &body, (Str *)NULL);
    return 1;
}

/* stamp_matches -- stamp_launcher over every file matching glob_pattern.
 * Returns how many were read. */
static int stamp_matches(const char *glob_pattern, const char *apps,
                         const char *id, const char *flags) {
    glob_t g;
    size_t i;
    int n = 0;

    if (glob(glob_pattern, 0, NULL, &g) == 0) {
        for (i = 0; i < g.gl_pathc; i++)
            if (file_exists(g.gl_pathv[i])
                && stamp_launcher(g.gl_pathv[i], apps, id, flags))
                n++;
    }
    globfree(&g);
    return n;
}

int osr_desktop_add_flags(const char *id, const char *pattern,
                          const char *flags) {
    /* A variable only so a unit test can aim at a fixture dir. */
    const char *p =
        env_str("OSR_DESKTOP_DIRS",
                "/usr/share/applications /usr/local/share/applications");
    Str apps, glob_pattern;
    int n = 0;

    str_initv(&apps, &glob_pattern, (Str *)NULL);
    str_addzz(&apps, osr_mod_home(), "/.local/share/applications",
              (const char *)NULL);
    osr_mkdir_p(str_text(&apps));

    while (*p != '\0') {
        const char *start;

        while (*p == ' ') p++;
        start = p;
        while (*p != '\0' && *p != ' ') p++;
        if (p == start) continue;

        str_reset(&glob_pattern);
        str_add(&glob_pattern, start, (size_t)(p - start));
        str_addzz(&glob_pattern, "/", pattern, (const char *)NULL);
        n += stamp_matches(str_text(&glob_pattern), str_text(&apps), id, flags);
    }

    if (n > 0 && osr_have_cmd("update-desktop-database")) {
        char *argv[3];
        argv[0] = (char *)"update-desktop-database";
        argv[1] = apps.p;
        argv[2] = NULL;
        (void)osr_run_user_quiet(argv);
    }
    str_freev(&apps, &glob_pattern, (Str *)NULL);
    return n;
}
#endif /* !_WIN32 */

/* --- wallpaper (§6) ------------------------------------------------------ */

int osr_is_image(const char *path) {
    static const char *exts[] = { ".jpg", ".jpeg", ".png", ".webp",
                                  ".bmp", ".gif",  ".JPG", ".JPEG",
                                  ".PNG", ".WEBP", NULL };
    size_t i;
    if (!file_exists(path)) return 0;
    for (i = 0; exts[i] != NULL; i++)
        if (ends_with(path, exts[i])) return 1;
    return 0;
}

/* list_images -- append every image directly in dir to out, one per line,
 * in osr_list_dir's sorted order. */
static void list_images(Str *out, const char *dir) {
    Str names, full;
    size_t pos = 0;
    Line line;

    str_initv(&names, &full, (Str *)NULL);
    osr_list_dir(&names, dir, NULL, NULL);
    while (next_line(str_text(&names), names.len, &pos, &line)) {
        str_setz(&full, dir, "/", (const char *)NULL);
        str_add(&full, line.start, line.len);
        if (osr_is_image(str_text(&full)))
            str_addzz(out, str_text(&full), "\n", (const char *)NULL);
    }
    str_freev(&names, &full, (Str *)NULL);
}

void osr_theme_wallpapers(Str *out, const char *theme_dir) {
    Str dir;

    if (theme_dir == NULL || *theme_dir == '\0') return;
    str_init(&dir);
    str_addzz(&dir, theme_dir, "/wallpapers", (const char *)NULL);
    list_images(out, str_text(&dir));
    str_free(&dir);
}

/* first_line -- out set to the first line of lines, without its newline. */
static void first_line(Str *out, const Str *lines) {
    size_t pos = 0;
    Line l;
    str_reset(out);
    if (next_line(str_text(lines), lines->len, &pos, &l))
        str_add(out, l.start, l.len);
}

void osr_theme_wallpaper(Str *out) {
    const char *dir = osr_mod_theme_dir();
    const char *theme = osr_mod_theme();
    Str all;

    str_reset(out);
    if (*dir == '\0') return;

    if (*theme != '\0') {
        Str key, pick;
        str_init(&key);
        str_addzz(&key, "wallpaper.", theme, (const char *)NULL);
        str_init(&pick);
        osr_state_get(&pick, str_text(&key));
        str_free(&key);
        /* A recorded choice whose file is gone falls back to the default. */
        if (pick.len > 0 && osr_is_image(str_text(&pick))) {
            str_add(out, str_text(&pick), pick.len);
            str_free(&pick);
            return;
        }
        str_free(&pick);
    }

    str_init(&all);
    osr_theme_wallpapers(&all, dir);
    first_line(out, &all);
    str_free(&all);
}

void osr_install_wallpaper_file(Str *out, const char *src) {
    Str dir, dst, base;

    str_reset(out);
    if (src == NULL || *src == '\0') return;

    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/Pictures/Wallpapers", (const char *)NULL);
    str_init(&base);
    base_of(&base, src);
    str_init(&dst);
    str_add(&dst, str_text(&dir), dir.len);
    str_addc(&dst, '/');
    str_add(&dst, str_text(&base), base.len);
    str_free(&base);

    /* Rerun-safe (§2): an identical copy is left where it is, timestamps and
     * all, so a reapply does not churn the file every consumer points at. */
    if (!osr_files_equal(src, str_text(&dst))) {
        osr_mkdir_p(str_text(&dir));
        (void)osr_cp(src, str_text(&dst), 0);
    }
    str_add(out, str_text(&dst), dst.len);
    str_freev(&dir, &dst, (Str *)NULL);
}

void osr_install_wallpaper(Str *out) {
    Str src;
    str_init(&src);
    osr_theme_wallpaper(&src);
    if (src.len == 0) {
        str_reset(out);
        str_free(&src);
        return;
    }
    osr_install_wallpaper_file(out, str_text(&src));
    str_free(&src);
}

int osr_install_wallpaper_layer(const char *src, const char *dst) {
    Str wp, out;
    char *buf;
    size_t len, i;
    int ok;
    static const char MARK[] = "{{WALLPAPER_PATH}}";
    const size_t mlen = sizeof(MARK) - 1;

    str_init(&wp);
    osr_install_wallpaper(&wp);

    buf = read_or_die(src, &len, "install_wallpaper_layer: source");
    str_init(&out);
    for (i = 0; i < len;) {
        if (i + mlen <= len && memcmp(buf + i, MARK, mlen) == 0) {
            str_add(&out, str_text(&wp), wp.len);
            i += mlen;
        } else {
            str_addc(&out, buf[i]);
            i++;
        }
    }
    free(buf);
    str_free(&wp);

    ok = install_transformed("osr-wallpaper-layer-", "", &out, dst);
    str_free(&out);
    return ok;
}

#ifdef _WIN32

void osr_wallpaper_set_live(const char *img) {
    /* SPI_SETDESKWALLPAPER wants an absolute path, which every caller holds.
     * XP takes only BMP; JPG and PNG work from Vista on. A 0 return is an RDP
     * or service session with no desktop: the headless non-failure (§9). */
    if (!SystemParametersInfoA(SPI_SETDESKWALLPAPER, 0, (PVOID)img,
                               SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)) {
        osr_infof("no desktop to paint (headless session) - recorded %s", img);
    }
}

#else /* !_WIN32 */

/* file_uri -- append path as the file:// URI GNOME stores, everything outside
 * the unreserved set percent-encoded (spaces, non-ASCII UTF-8 bytes). */
static void file_uri(Str *out, const char *path) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *p = (const unsigned char *)path;
    size_t i;

    str_addz(out, "file://");
    for (i = 0; p[i] != '\0'; i++) {
        unsigned char c = p[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'
            || c == '~' || c == '/') {
            str_addc(out, (char)c);
        } else {
            str_addc(out, '%');
            str_addc(out, hex[c >> 4]);
            str_addc(out, hex[c & 0x0f]);
        }
    }
}

/* gnome_wallpaper -- set img through gsettings, which is how GNOME paints:
 * the Shell owns the root window, so feh is painted over. Both URI keys,
 * because GNOME 42+ picks one by color-scheme. Returns 1 when this is a GNOME
 * session and the writes were attempted. */
static int gnome_wallpaper(const char *img) {
    static const char *const keys[] = { "picture-uri", "picture-uri-dark",
                                        NULL };
    Str uri;
    char *argv[6];
    int i;

    if (!osr_gnome_is_session() || !osr_have_cmd(osr_gsettings())) return 0;

    str_init(&uri);
    file_uri(&uri, img);
    argv[0] = (char *)osr_gsettings();
    argv[1] = (char *)"set";
    argv[2] = (char *)"org.gnome.desktop.background";
    argv[4] = (char *)str_text(&uri);
    argv[5] = NULL;
    for (i = 0; keys[i] != NULL; i++) {
        argv[3] = (char *)keys[i];
        if (osr_run_user_quiet(argv) != 0)
            osr_warnf("could not set %s - the desktop keeps its wallpaper",
                      keys[i]);
    }
    str_free(&uri);
    return 1;
}

void osr_wallpaper_set_live(const char *img) {
    char *argv[5];

    if (osr_have_cmd("swww")) {
        argv[0] = (char *)"swww";
        argv[1] = (char *)"img";
        argv[2] = (char *)img;
        argv[3] = NULL;
        if (osr_run_user_quiet(argv) != 0)
            osr_warnf("swww failed to set wallpaper");
    } else if (osr_have_cmd("hyprctl")) {
        Str spec;
        str_init(&spec);
        str_addc(&spec, ','); /* `,<path>`: every monitor */
        str_addz(&spec, img);
        argv[0] = (char *)"hyprctl";
        argv[1] = (char *)"hyprpaper";
        argv[2] = (char *)"wallpaper";
        argv[3] = spec.p;
        argv[4] = NULL;
        if (osr_run_user_quiet(argv) != 0) osr_warnf("hyprpaper failed");
        str_free(&spec);
    } else if (osr_have_cmd("feh")) {
        argv[0] = (char *)"feh";
        argv[1] = (char *)"--bg-scale";
        argv[2] = (char *)img;
        argv[3] = NULL;
        if (osr_run_user_quiet(argv) != 0)
            osr_warnf("feh failed to set wallpaper");
    } else if (!gnome_wallpaper(img)) {
        /* A container, an ssh session, a CI host: nothing to paint, and that
         * is not a failure (§9). The record is still the answer. */
        osr_infof("no wallpaper setter (headless) - recorded %s", img);
    }
}

#endif /* _WIN32 */

void osr_wallpaper_record(const char *img) {
    Str dir, file, line;

    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/.config/osr", (const char *)NULL);
    osr_mkdir_p(str_text(&dir));

    /* A bare path on a line: non-shell consumers read it (a lock screen, a
     * bar). */
    str_init(&file);
    str_add(&file, str_text(&dir), dir.len);
    str_addz(&file, "/wallpaper");
    str_init(&line);
    str_addzz(&line, img, "\n", (const char *)NULL);
    (void)write_as_user(str_text(&file), str_text(&line), line.len);
    (void)osr_state_set("wallpaper", img);

    str_freev(&line, &file, &dir, (Str *)NULL);
}

int osr_apply_wallpaper(void) {
    Str wp;
    str_init(&wp);
    osr_install_wallpaper(&wp);
    if (wp.len == 0) {
        str_free(&wp);
        return 1;
    }
    osr_wallpaper_record(str_text(&wp));
    osr_wallpaper_set_live(str_text(&wp));
    str_free(&wp);
    return 1;
}

/* add_unseen -- append path and a newline to out unless an earlier path had
 * the same basename. seen is "|a|b|", the basenames so far, and grows. */
static void add_unseen(Str *out, Str *seen, const char *path) {
    Str needle;

    str_init(&needle);
    str_addc(&needle, '|');
    base_of(&needle, path);
    str_addc(&needle, '|');
    if (strstr(str_text(seen), str_text(&needle)) == NULL) {
        str_add(seen, needle.p + 1, needle.len - 1);
        str_addzz(out, path, "\n", (const char *)NULL);
    }
    str_free(&needle);
}

void osr_wallpaper_library(Str *out) {
    Str all, dir, path, seen;
    size_t pos = 0;
    Line l;

    str_initv(&all, &dir, &path, &seen, (Str *)NULL);
    osr_theme_wallpapers(&all, osr_mod_theme_dir());
    /* Every image ever applied was copied here, so this half accretes into a
     * library across themes. */
    str_addzz(&dir, osr_mod_home(), "/Pictures/Wallpapers", (const char *)NULL);
    list_images(&all, str_text(&dir));

    str_addc(&seen, '|');
    while (next_line(str_text(&all), all.len, &pos, &l)) {
        str_reset(&path);
        str_add(&path, l.start, l.len);
        add_unseen(out, &seen, str_text(&path));
    }
    str_freev(&all, &dir, &path, &seen, (Str *)NULL);
}

/* absolute -- out set to path made absolute, the form every consumer stores:
 * the directory resolved, the last component kept as given. */
static void absolute(Str *out, const char *path) {
    Str dir, base;
    char buf[4096];

    str_reset(out);
    if (*path == '/') {
        str_addz(out, path);
        return;
    }

    str_init(&dir);
    dir_of(&dir, path);
    str_init(&base);
    base_of(&base, path);
    if (osr_absolute_dir(str_text(&dir), buf, sizeof(buf)))
        str_addz(out, buf);
    else
        str_addz(out, str_text(&dir));
    str_addc(out, '/');
    str_add(out, str_text(&base), base.len);
    str_freev(&dir, &base, (Str *)NULL);
}

/* quiet_record_and_paint -- osr_wallpaper_record and osr_wallpaper_set_live
 * with stdout moved to stderr meanwhile: osr_choose_wallpaper's stdout is its
 * answer, and a "no wallpaper setter" line in a caller's `$( )` would corrupt
 * the path. */
static void quiet_record_and_paint(const char *img) {
    int saved_stdout = dup(1);

    fflush(stdout);
    if (dup2(2, 1) >= 0) {
        osr_wallpaper_record(img);
        osr_wallpaper_set_live(img);
        fflush(stdout);
    }
    if (saved_stdout >= 0) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
    }
}

void osr_choose_wallpaper(Str *out, const char *path) {
    Str src;

    if (!osr_is_image(path)) osr_die("not an image: %s", path);

    str_init(&src);
    absolute(&src, path);

    /* Keyed by theme: nord -> gruvbox -> nord brings back nord's pick. */
    if (*osr_mod_theme() != '\0') {
        Str key;
        str_init(&key);
        str_addzz(&key, "wallpaper.", osr_mod_theme(), (const char *)NULL);
        (void)osr_state_set(str_text(&key), str_text(&src));
        str_free(&key);
    }

    osr_install_wallpaper_file(out, str_text(&src));
    str_free(&src);
    quiet_record_and_paint(str_text(out));
}

/* --- the command --------------------------------------------------------- */

/* config_usage -- the subcommands, to stderr. Returns 2. */
static int config_usage(void) {
    static const char *const lines[] = {
        "usage: osr config <subcommand> [args]\n\n",
        "  seed-once <src> <dst>            copy only when dst is absent\n",
        "  seed-empty <dst>                 create it empty when absent\n",
        "  zsh-loader <rc-dir> <zshrc>      own the rc.d loader block\n",
        "  zsh-zshenv <zshenv>              own the .zshenv block\n",
        "  xprofile-loader <dir> <file>     own the .xprofile loader block\n",
        "  json <base> <fragment> <dst>     base with the rice's keys merged over it\n",
        "  starship <base> <palette> <dst>  base body plus the rice palette\n",
        "  foot-palette <src> <dst>         palette, section names per foot version\n",
        "  alacritty <src> <dst>            config, [general] per alacritty version\n",
        "  apply <name>                     a theme's config/<name> dir into ~/.config\n",
        "  mozilla-profiles <root>          every profile dir, one per line\n",
        "  mozilla <root> <user.js> <userChrome.css>   the layer into each profile\n",
        "  is-image <path>                  exit 0 when it is one\n",
        "  wallpapers [theme-dir]           the theme's images, one per line\n",
        "  wallpaper                        the wallpaper this theme should use\n",
        "  install-wallpaper                install it, print where it landed\n",
        "  install-wallpaper-file <src>     install one image into the library\n",
        "  wallpaper-layer <src> <dst>      a layer with {{WALLPAPER_PATH}} filled in\n",
        "  wallpaper-record <path>          write it down (file + state)\n",
        "  wallpaper-set <path>             hand it to the session's setter\n",
        "  apply-wallpaper                  install + record + paint\n",
        "  wallpaper-library                every image the user can pick\n",
        "  choose-wallpaper <path>          make it this theme's wallpaper\n",
        NULL
    };
    Str text;

    str_init(&text);
    str_addlines(&text, lines);
    err_flush(&text);
    str_free(&text);
    return 2;
}

/* print_path -- run fn, one of the entry points that yield a path or a list,
 * and print what it yielded as is. Returns 0. */
static int print_path(void (*fn)(Str *)) {
    Str out;
    str_init(&out);
    fn(&out);
    out_flush(&out);
    str_free(&out);
    return 0;
}

/* print_path_of -- print_path for an entry point taking one argument. */
static int print_path_of(void (*fn)(Str *, const char *), const char *arg) {
    Str out;
    str_init(&out);
    fn(&out, arg);
    out_flush(&out);
    str_free(&out);
    return 0;
}

int osr_config_main(int argc, char **argv) {
    /* Over 40 lines: one dispatch line per subcommand. */
    if (argc < 2) return config_usage();

    if (strcmp(argv[1], "seed-once") == 0 && argc == 4)
        return osr_seed_once(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "seed-empty") == 0 && argc == 3)
        return osr_seed_empty(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "zsh-loader") == 0 && argc == 4)
        return osr_install_zsh_loader(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "zsh-zshenv") == 0 && argc == 3)
        return osr_install_zsh_zshenv(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "xprofile-loader") == 0 && argc == 4)
        return osr_install_xprofile_loader(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "json") == 0 && argc == 5)
        return osr_compose_json_config(argv[2], argv[3], argv[4]) ? 0 : 1;
    if (strcmp(argv[1], "starship") == 0 && argc == 5)
        return osr_compose_starship_config(argv[2], argv[3], argv[4]) ? 0 : 1;
    if (strcmp(argv[1], "foot-palette") == 0 && argc == 4)
        return osr_install_foot_palette(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "alacritty") == 0 && argc == 4)
        return osr_install_alacritty_config(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "apply") == 0 && argc == 3)
        return osr_apply_config(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "mozilla-profiles") == 0 && argc == 3)
        return print_path_of(osr_mozilla_profiles, argv[2]);
    if (strcmp(argv[1], "mozilla") == 0 && argc == 5)
        return osr_install_mozilla_layer(argv[2], argv[3], argv[4]) ? 0 : 1;

    /* A single path is printed without a newline: callers use it as is. */
    if (strcmp(argv[1], "is-image") == 0 && argc == 3)
        return osr_is_image(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "wallpapers") == 0 && (argc == 2 || argc == 3))
        return print_path_of(osr_theme_wallpapers,
                             argc == 3 ? argv[2] : osr_mod_theme_dir());
    if (strcmp(argv[1], "wallpaper") == 0 && argc == 2)
        return print_path(osr_theme_wallpaper);
    if (strcmp(argv[1], "install-wallpaper") == 0 && argc == 2)
        return print_path(osr_install_wallpaper);
    if (strcmp(argv[1], "install-wallpaper-file") == 0 && argc == 3)
        return print_path_of(osr_install_wallpaper_file, argv[2]);
    if (strcmp(argv[1], "wallpaper-layer") == 0 && argc == 4)
        return osr_install_wallpaper_layer(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "wallpaper-record") == 0 && argc == 3) {
        osr_wallpaper_record(argv[2]);
        return 0;
    }
    if (strcmp(argv[1], "wallpaper-set") == 0 && argc == 3) {
        osr_wallpaper_set_live(argv[2]);
        return 0;
    }
    if (strcmp(argv[1], "apply-wallpaper") == 0 && argc == 2)
        return osr_apply_wallpaper() ? 0 : 1;
    if (strcmp(argv[1], "wallpaper-library") == 0 && argc == 2)
        return print_path(osr_wallpaper_library);
    if (strcmp(argv[1], "choose-wallpaper") == 0 && argc == 3)
        return print_path_of(osr_choose_wallpaper, argv[2]);
    return config_usage();
}
