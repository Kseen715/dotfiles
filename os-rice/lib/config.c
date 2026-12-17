/* lib/config.c -- lib/config.sh's layering, composing and version-adapting
 * half. See lib/config.h.
 *
 * Two shapes repeat here and are worth naming once:
 *
 *   - a file is TRANSFORMED and then installed (foot's section names,
 *     alacritty's [general], starship's palette table). The transform is a
 *     line filter, the install is osr_install_file, which carries the
 *     once-only .bak and the content-equal skip (§2).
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
/* <io.h> for the descriptor shuffle in osr_choose_wallpaper, under the names
 * the Microsoft runtime publishes them by: dup/dup2/close are POSIX spellings
 * that MSVC declares nowhere (mingw does, which is why only the cl leg
 * noticed). Aliased rather than spelled at the call site, because what the
 * three lines there are doing -- redirect this function's stdout to stderr for
 * the duration -- reads worse in underscores. */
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

/* --- local plumbing --------------------------------------------------------
 */

static const char *tmp_root(void) {
    const char *t = env_str("TMPDIR", "/tmp");
    return *t != '\0' ? t : "/tmp";
}

/* tmp_path -- "${TMPDIR:-/tmp}/<stem>$$<suffix>", the name lib/config.sh built
 * for its own temporaries. Same shape on purpose: a leftover from a killed run
 * is recognizable as ours either way. */
static void tmp_path(Str *out, const char *stem, const char *suffix) {
    str_setz(out, tmp_root(), "/", stem, (const char *)NULL);
    str_addl(out, osr_pid());
    str_addz(out, suffix);
}

/* dir_of -- `dirname`. */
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

/* write_file -- bytes to a path THIS process owns (a temporary). The installed
 * copy is made by osr_install_file / cp as the user; nothing here writes into
 * the user's home directly. */
static int write_file(const char *path, const char *text, size_t len) {
    FILE *f = fopen(path, "wb");
    int ok;
    if (f == NULL) return 0;
    ok = len == 0 || fwrite(text, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* user_cp -- `as_user cp [-rf] <src> <dst>`. */
static int user_cp(const char *src, const char *dst, int recursive) {
    char *argv[5];
    argv[0] = (char *)"cp";
    argv[1] = (char *)(recursive ? "-rf" : "-f");
    argv[2] = (char *)src;
    argv[3] = (char *)dst;
    argv[4] = NULL;
    return osr_run_user(argv) == 0;
}

/* mkdir_parent -- `as_user mkdir -p "$(dirname "$path")"`. */
static void mkdir_parent(const char *path) {
    Str dir;
    str_init(&dir);
    dir_of(&dir, path);
    osr_mkdir_p(str_text(&dir));
    str_free(&dir);
}

/* install_transformed -- write text to a temporary and install it, which is
 * every `sed ... >"$tmp"; backup_copy "$tmp" "$dst"; rm -f "$tmp"` in
 * lib/config.sh. */
static int install_transformed(const char *stem, const char *suffix,
                               const Str *text, const char *dst) {
    Str tmp;
    int ok;

    str_init(&tmp);
    tmp_path(&tmp, stem, suffix);
    if (!write_file(str_text(&tmp), str_text(text), text->len)) {
        str_free(&tmp);
        osr_die("could not write %s", str_text(&tmp));
    }
    ok = osr_install_file(str_text(&tmp), dst);
    remove(str_text(&tmp));
    str_free(&tmp);
    return ok;
}

/* read_or_die -- a source file that must be there, as bytes. */
static char *read_or_die(const char *path, size_t *len, const char *what) {
    char *buf = slurp(path, len);
    if (buf == NULL) osr_die("%s: not found: %s", what, path);
    return buf;
}

/* tool_version -- the first line of `<tool> --version`, "" when the tool is not
 * on PATH. The parsing differs per tool, so this only fetches. */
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

/* line_is -- does this line equal that text exactly (a sed `^...$` match). */
static int line_is(const Line *l, const char *text) {
    size_t n = strlen(text);
    return l->len == n && memcmp(l->start, text, n) == 0;
}

/* --- seeded layers ---------------------------------------------------------
 */

int osr_seed_once(const char *src, const char *dst) {
    if (osr_path_taken(dst)) { /* `[ -e ]`: a dangling symlink counts */
        osr_infof("keeping existing %s (seeded once)", dst);
        return 1;
    }
    mkdir_parent(dst);
    return user_cp(src, dst, 0);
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

/* --- owned blocks ----------------------------------------------------------
 */

void osr_compose_block(Str *out, const char *path, const char *name,
                       const char *body) {
    Str begin, end, text;
    char *buf;
    size_t len;

    str_init(&begin);
    str_addzz(&begin, "# >>> os-rice:", name, " >>>", (const char *)NULL);
    str_init(&end);
    str_addzz(&end, "# <<< os-rice:", name, " <<<", (const char *)NULL);

    /* `_eb_body=$(cat)` -- the command substitution ate the trailing newlines,
     * and the writer below puts exactly one back. */
    str_init(&text);
    str_addz(&text, body);
    str_trim_trailing(&text, '\n');

    buf = slurp(path, &len);
    if (buf != NULL) {
        size_t pos = 0;
        Line line;
        int has_marker = 0;
        size_t i;
        /* `grep -qF "$_eb_begin"` -- a SUBSTRING search, deliberately not the
         * exact-line test the rewrite uses. The two disagree on a file whose
         * last line had no newline when the block was first appended, and
         * reproducing that disagreement is the point: what the sh version
         * produced there is what is on disk today. */
        for (i = 0; i + begin.len <= len && !has_marker; i++) {
            if (memcmp(buf + i, str_text(&begin), begin.len) == 0)
                has_marker = 1;
        }
        if (has_marker) {
            int skip = 0;
            while (next_line(buf, len, &pos, &line)) {
                if (line_is(&line, str_text(&begin))) {
                    skip = 1;
                    continue;
                }
                if (line_is(&line, str_text(&end))) {
                    skip = 0;
                    continue;
                }
                if (!skip) {
                    str_add(out, line.start, line.len);
                    str_addc(out, '\n');
                }
            }
        } else {
            str_add(out, buf, len);
            /* A file whose last line has no newline is common -- an editor
             * without the setting, a `printf` without the \n, a heredoc the
             * user trimmed. Appending the begin marker straight onto it welds
             * two things together and breaks both: the user's last line stops
             * being that line, and the marker stops being a marker, so the
             * NEXT run does not recognise its own block and appends a second
             * one. One newline, added only when it is missing. */
            if (len > 0 && buf[len - 1] != '\n') str_addc(out, '\n');
        }
        free(buf);
    }

    str_add(out, str_text(&begin), begin.len);
    str_addc(out, '\n');
    str_add(out, str_text(&text), text.len);
    str_addc(out, '\n');
    str_add(out, str_text(&end), end.len);
    str_addc(out, '\n');

    str_freev(&text, &begin, &end, (Str *)NULL);
}

int osr_ensure_block(const char *path, const char *name, const char *body) {
    Str out, tmp;
    int ok;

    mkdir_parent(path);
    str_init(&out);
    osr_compose_block(&out, path, name, body);
    str_init(&tmp);
    tmp_path(&tmp, "osr-block-", "");
    if (!write_file(str_text(&tmp), str_text(&out), out.len)) {
        str_freev(&out, &tmp, (Str *)NULL);
        return 0;
    }
    ok = user_cp(str_text(&tmp), path, 0);
    remove(str_text(&tmp));
    str_freev(&out, &tmp, (Str *)NULL);
    return ok;
}

/* loader_body -- the two-line loader both drop-in dirs get: source every file
 * in lexical order, then drop the loop variable. `dir` is expanded here (it is
 * the installer's answer), `$_f` is not (it is the shell's, at login). */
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
    /* Debian and Ubuntu ship an /etc/zsh/zshrc that calls compinit before
     * ~/.zshrc is read, so no rc.d layer can get in front of it -- and
     * oh-my-zsh then calls compinit again with its own fpath, ~82 ms thrown
     * away. skip_global_compinit is the opt-out those distros document. On a
     * distro whose /etc/zsh/zshrc never reads it, this is an unused
     * assignment, so it ships unconditionally. */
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

/* --- composed configs ------------------------------------------------------
 */

/* PY_MERGE -- lib/config.sh's heredoc, byte for byte. The merge stays in
 * python3 rather than becoming C: json.dump's key order, two-space indent and
 * ensure_ascii=False are the output contract here, and reimplementing them is
 * a way to differ from the installed files, not a way to drop a dependency. */
static const char PY_MERGE[] =
    "import json, sys\n"
    "base = json.load(open(sys.argv[1]))\n"
    "base.update(json.load(open(sys.argv[2])))\n"
    "out = open(sys.argv[3], \"w\")\n"
    "json.dump(base, out, indent=2, ensure_ascii=False)\n"
    "out.write(\"\\n\")\n";

/* py_merge -- run it over base and frag, leaving the merged JSON in out_path.
 *
 * The sh original fed the script to `python3 -` on stdin, through a heredoc.
 * That needed a fork to write into, so instead the script is written to a
 * temp file and named on the command line -- which is the same invocation
 * from python's point of view, works with no fork at all, and makes the
 * failing command something a reader can run by hand.
 */
static int py_merge(const char *base, const char *frag, const char *out_path) {
    Str script;
    char *argv[6];
    FILE *fp;
    int rc;

    str_init(&script);
    str_addzz(&script, osr_tmpdir(), "/osr-json-merge-", (const char *)NULL);
    str_addl(&script, osr_pid());
    str_addz(&script, ".py");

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
        /* The shell did not check either: python3 wrote nothing, and
         * backup_copy then refused an empty/absent source. Say so instead. */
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
    /* `sed '/^\[palettes\.theme\]/,$d'`: the base up to its own default palette
     * table, which must stay LAST in the file. */
    while (next_line(bbuf, blen, &pos, &line)) {
        /* sed's address is a PREFIX match, not a whole-line one. */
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

/* --- configs adapted to the installed app ----------------------------------
 */

/* foot_knows_theme_sections -- true when the installed foot understands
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
    /* `sed -n 's/^foot version: \([0-9][0-9.]*\).*'` -- the prefix is required.
     */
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

/* alacritty_ver -- "<major> <minor>" of the installed Alacritty, or no version
 * at all when there is none on PATH or the line does not parse. */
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
        /* Below 0.13 the format was YAML and this file is ignored entirely --
         * say so rather than pretend it landed. */
        osr_warnf(
            "alacritty %ld.%ld predates the TOML config (0.13) - it reads alacritty.yml and will ignore %s",
            maj, min, dst);
    }
    if (maj > 0 || min >= 14) return osr_install_file(src, dst);

    buf = read_or_die(src, &len, "install_alacritty_config: source");
    str_init(&out);
    while (next_line(buf, len, &pos, &line)) {
        if (line_is(&line, "[general]"))
            continue; /* `sed '/^\[general\]$/d'` */
        str_add(&out, line.start, line.len);
        str_addc(&out, '\n');
    }
    free(buf);
    ok = install_transformed("osr-alacritty-", ".toml", &out, dst);
    str_free(&out);
    return ok;
}

/* --- whole directories ------------------------------------------------------
 */

int osr_apply_config(const char *name) {
    Str src, dst;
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
    /* Trailing /. and /: the CONTENTS are copied, so the directory does not end
     * up nested inside itself on a rerun. */
    str_addz(&src, "/.");
    str_addc(&dst, '/');
    ok = user_cp(str_text(&src), str_text(&dst), 1);
    str_freev(&src, &dst, (Str *)NULL);
    return ok;
}

/* --- Mozilla profiles -------------------------------------------------------
 */

/* add_profile -- one directory onto the list, ignoring anything that is not a
 * directory (a profiles.ini row for a profile that was deleted). */
static void add_profile(Str *out, const char *path) {
    if (!dir_exists(path)) return;
    str_addzz(out, path, "\n", (const char *)NULL);
}

/* glob_profiles -- the `*.default*` / `*.dev-edition*` fallback, for a profile
 * created before profiles.ini was written. */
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
        /* `*.default*` is a pattern over the entries, not a directory name --
         * osr_glob_match is the same `*`-only matcher the release-asset
         * picker uses, anchored at both ends the way a shell glob is. */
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

    /* `sed -n 's/^[[:space:]]*Path=//p'`. Path= is relative to the root unless
     * the value is absolute. */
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
        if (*p != '/') { str_addzz(&path, root, "/", (const char *)NULL); }
        str_add(&path, p, n);
        add_profile(out, str_text(&path));
        str_free(&path);
    }
    free(buf);
}

int osr_install_mozilla_layer(const char *root, const char *user_js,
                              const char *user_chrome) {
    Str profiles;
    size_t pos = 0;
    Line line;
    long n = 0;

    str_init(&profiles);
    osr_mozilla_profiles(&profiles, root);
    /* Split on newlines, where lib/config.sh split an unquoted `$(...)` on
     * whitespace: same list for every path without spaces in it, and the right
     * answer for the ones with. */
    while (next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        Str dir, dst;

        if (line.len == 0) continue;
        n++;
        str_init(&dir);
        str_add(&dir, line.start, line.len);
        if (user_js != NULL && *user_js != '\0' && file_exists(user_js)) {
            str_init(&dst);
            str_addzz(&dst, str_text(&dir), "/user.js", (const char *)NULL);
            osr_install_layer(user_js, str_text(&dst));
            str_free(&dst);
        }
        if (user_chrome != NULL && *user_chrome != '\0'
            && file_exists(user_chrome)) {
            str_init(&dst);
            str_addzz(&dst, str_text(&dir), "/chrome", (const char *)NULL);
            osr_mkdir_p(str_text(&dst));
            str_addz(&dst, "/userChrome.css");
            osr_install_layer(user_chrome, str_text(&dst));
            str_free(&dst);
        }
        str_free(&dir);
    }
    str_free(&profiles);

    if (n == 0) {
        osr_warnf(
            "no profile under %s yet - launch the app once, then rerun this module",
            root);
    } else {
        osr_infof("applied Mozilla layer to %ld profile(s) under %s", n, root);
    }
    return 1;
}

/* same_content -- `cmp -s a b`. */
static int same_content(const char *a, const char *b) {
    char *ba, *bb;
    size_t la, lb;
    int same;

    ba = slurp(a, &la);
    if (ba == NULL) return 0;
    bb = slurp(b, &lb);
    if (bb == NULL) {
        free(ba);
        return 0;
    }
    same = la == lb && (la == 0 || memcmp(ba, bb, la) == 0);
    free(ba);
    free(bb);
    return same;
}

/* write_as_user -- bytes into a file the RICED USER owns: a temporary this
 * process writes, then `as_user cp -f`. A module run under sudo must not leave
 * a root-owned file in the user's home. */
static void write_as_user(const char *path, const char *text, size_t len) {
    Str tmp;
    str_init(&tmp);
    tmp_path(&tmp, "osr-write-", "");
    if (write_file(str_text(&tmp), text, len)) {
        (void)user_cp(str_text(&tmp), path, 0);
        remove(str_text(&tmp));
    }
    str_free(&tmp);
}

/* --- .desktop launcher switches ---------------------------------------------
 */
#ifndef _WIN32
/* stamp_exec -- `sed "s|^Exec=\\([^ ]*\\)|Exec=\\1 <flags>|"`: insert the
 * switches straight after the binary in every Exec= line ([Desktop Action]
 * entries included) and before the %U field code -- positional arguments after
 * it are URLs, not switches. */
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
        /* The bookkeeping keys belong to [Desktop Entry]; a .desktop file puts
         * that section first, so straight after its header is the one spot
         * that is inside it whatever [Desktop Action] blocks follow. */
        if (line.len == 15 && memcmp(line.start, "[Desktop Entry]", 15) == 0)
            str_addz(out, keys);
    }
}

/* OSR_FLAGS_KEY -- the prefix of the bookkeeping key each caller's switch list
 * is remembered under, `X-OSR-Flags-<id>=`. It lives in the [Desktop Entry]
 * section of the user copy, which is the only durable place to record WHOSE
 * switches are whose: Exec= itself cannot say, so a second run reading Exec=
 * back has no way to tell a switch this caller no longer wants from one
 * another module put there. */
#define OSR_FLAGS_KEY "X-OSR-Flags-"

/* flags_line_id -- if the line is `X-OSR-Flags-<id>=<list>`, point *val at the
 * list and return the id's length; otherwise 0. */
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

int osr_desktop_add_flags(const char *id, const char *pattern,
                          const char *flags) {
    /* A variable only so a unit test can aim at a fixture dir. */
    const char *dirs =
        env_str("OSR_DESKTOP_DIRS",
                "/usr/share/applications /usr/local/share/applications");
    const char *p = dirs;
    Str apps, dst, body;
    int n = 0;

    str_init(&apps);
    str_addzz(&apps, osr_mod_home(), "/.local/share/applications",
              (const char *)NULL);
    osr_mkdir_p(str_text(&apps));
    str_initv(&dst, &body, (Str *)NULL);

    while (*p != '\0') {
        const char *start;
        Str glob_pattern;
        glob_t g;
        size_t i;

        while (*p == ' ') p++;
        start = p;
        while (*p != '\0' && *p != ' ') p++;
        if (p == start) continue;

        str_init(&glob_pattern);
        str_add(&glob_pattern, start, (size_t)(p - start));
        str_addz(&glob_pattern, "/");
        str_addz(&glob_pattern, pattern);
        if (glob(str_text(&glob_pattern), 0, NULL, &g) == 0) {
            for (i = 0; i < g.gl_pathc; i++) {
                Str base, merged, keys;
                char *sys, *old = NULL;
                size_t slen, olen = 0;
                int placed = 0;

                if (!file_exists(g.gl_pathv[i])) continue;
                str_init(&base);
                base_of(&base, g.gl_pathv[i]);
                str_setz(&dst, str_text(&apps), "/", str_text(&base),
                         (const char *)NULL);

                /* The VENDOR's file is always the source. The user copy is a
                 * derived artefact -- rebuilt from scratch every run, so a
                 * switch dropped from a module's list disappears with it
                 * instead of surviving in a copy that is its own input. */
                sys = slurp(g.gl_pathv[i], &slen);
                if (sys == NULL) {
                    str_free(&base);
                    continue;
                }
                n++;
                if (file_exists(str_text(&dst)))
                    old = slurp(str_text(&dst), &olen);

                /* What the other modules asked for, read back from the copy's
                 * own bookkeeping keys, with this caller's list merged in at
                 * its sorted position -- the order must not depend on which
                 * module ran last, or two of them rewrite the file forever. */
                str_initv(&merged, &keys, (Str *)NULL);
                if (old != NULL) {
                    size_t pos = 0;
                    Line line;
                    while (next_line(old, olen, &pos, &line)) {
                        const char *kid, *val;
                        size_t klen, vlen;
                        klen = flags_line_id(&line, &kid, &val, &vlen);
                        if (klen == 0) continue;
                        if (klen == strlen(id) && memcmp(kid, id, klen) == 0)
                            continue; /* ours: replaced below */
                        if (!placed && strncmp(kid, id, klen) > 0) {
                            placed = 1;
                            str_addzz(&merged, flags, " ", (const char *)NULL);
                            str_addzz(&keys, OSR_FLAGS_KEY, id, "=", flags,
                                      "\n", (const char *)NULL);
                        }
                        str_add(&merged, val, vlen);
                        str_addc(&merged, ' ');
                        str_add(&keys, line.start, line.len);
                        str_addc(&keys, '\n');
                    }
                }
                if (!placed) {
                    str_addz(&merged, flags);
                    str_addzz(&keys, OSR_FLAGS_KEY, id, "=", flags, "\n",
                              (const char *)NULL);
                } else
                    while (merged.len > 0 && merged.p[merged.len - 1] == ' ') {
                        merged.p[--merged.len] = '\0'; /* no ` %U` gap */
                    }

                str_reset(&body);
                stamp_exec(&body, sys, slen, str_text(&merged),
                           str_text(&keys));
                free(sys);
                /* Byte-identical output is a rerun: leave the file's mtime be.
                 */
                if (old == NULL || olen != body.len
                    || memcmp(old, str_text(&body), olen) != 0) {
                    osr_infof("stamping launcher switches into %s",
                              str_text(&base));
                    osr_write_user(str_text(&dst), str_text(&body));
                }
                free(old);
                str_freev(&base, &merged, &keys, (Str *)NULL);
            }
        }
        globfree(&g);
        str_free(&glob_pattern);
    }

    if (n > 0 && osr_have_cmd("update-desktop-database")) {
        char *argv[3];
        argv[0] = (char *)"update-desktop-database";
        argv[1] = apps.p;
        argv[2] = NULL;
        (void)osr_run_user_quiet(argv);
    }
    str_freev(&apps, &dst, &body, (Str *)NULL);
    return n;
}
#endif /* !_WIN32 */

/* --- wallpaper -------------------------------------------------------------
 *
 * The shell resolved the wallpaper four times over (hyprpaper, hyprland's env,
 * gtklock, the recorded state) and the copies disagreed. Here it is resolved
 * once, installed once, and every consumer is handed the same absolute path.
 */

/* ends_with -- a case-sensitive suffix test, which is what the sh `case`
 * pattern list was: the uppercase spellings it accepts are listed one by one,
 * and .Gif is deliberately not among them. */
static int ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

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

void osr_theme_wallpapers(Str *out, const char *theme_dir) {
    Str dir;
    Str names;
    size_t pos = 0;
    Line line;

    if (theme_dir == NULL || *theme_dir == '\0') return;
    str_init(&dir);
    str_addzz(&dir, theme_dir, "/wallpapers", (const char *)NULL);
    str_init(&names);
    osr_list_dir(&names, str_text(&dir), NULL, NULL);
    while (next_line(str_text(&names), names.len, &pos, &line)) {
        Str full;
        str_init(&full);
        str_addzz(&full, str_text(&dir), "/", (const char *)NULL);
        str_add(&full, line.start, line.len);
        if (osr_is_image(str_text(&full))) {
            str_add(out, str_text(&full), full.len);
            str_addc(out, '\n');
        }
        str_free(&full);
    }
    str_freev(&names, &dir, (Str *)NULL);
}

/* first_line -- the `| head -n 1 | tr -d '\n'` at the end of
 * osr_theme_wallpaper: one path, no newline. */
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
        /* A recorded choice whose file is gone (deleted, checkout moved) falls
         * back to the theme default rather than failing the apply. */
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
    if (!file_exists(str_text(&dst)) || !same_content(src, str_text(&dst))) {
        osr_mkdir_p(str_text(&dir));
        (void)user_cp(src, str_text(&dst), 0);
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
    Str wp, body, out;
    char *buf;
    size_t len, i;
    int ok;
    static const char MARK[] = "{{WALLPAPER_PATH}}";
    const size_t mlen = sizeof(MARK) - 1;

    str_init(&wp);
    osr_install_wallpaper(&wp);

    buf = read_or_die(src, &len, "install_wallpaper_layer: source");
    str_initv(&out, &body, (Str *)NULL);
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
    str_freev(&body, &wp, (Str *)NULL);

    ok = install_transformed("osr-wallpaper-layer-", "", &out, dst);
    str_free(&out);
    return ok;
}

/* osr_wallpaper_set_live -- paint the image on the desktop right now.
 *
 * Best effort on both systems, and never fatal: a container, an ssh session
 * or a CI host has nothing to paint, and that is not a failure (section 9) --
 * the recorded path above is still the answer, and the next real session picks
 * it up.
 *
 * POSIX asks the session which setter it has; Windows has exactly one, and it
 * is a system call rather than a program.
 */
#ifdef _WIN32

void osr_wallpaper_set_live(const char *img) {
    /* SPI_SETDESKWALLPAPER wants an absolute path, which both callers already
     * hold (osr_install_wallpaper_file's own return, or the caller-resolved
     * path handed to osr_choose_wallpaper). JPG and PNG work from Vista on;
     * XP takes only BMP -- a known format gap on the older reach targets.
     *
     * A 0 return is the headless case: an RDP or service session has no
     * desktop to paint, which is the same non-failure as no setter on POSIX. */
    if (!SystemParametersInfoA(SPI_SETDESKWALLPAPER, 0, (PVOID)img,
                               SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)) {
        osr_infof("no desktop to paint (headless session) - recorded %s", img);
    }
}

#else /* !_WIN32 */

/* file_uri -- a path as the file:// URI GNOME stores. Everything outside the
 * unreserved set is percent-encoded, which covers the two things a wallpaper
 * path actually has: spaces, and the UTF-8 bytes of a non-ASCII filename. */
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

/* gnome_wallpaper -- GNOME paints from a setting, not from a command: there is
 * no `swww` to call, the Shell owns the root window, and X11 tools that draw on
 * it (feh) are painted over. Both URI keys are written because GNOME 42+ picks
 * between them by color-scheme, and a rice that set only one flips back to the
 * old image the moment the desktop switches to dark. Returns 1 when this is a
 * GNOME session and the writes were attempted. */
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
    } else if (gnome_wallpaper(img)) {
        /* Painted through gsettings, above. */
    } else {
        /* A container, an ssh session, a CI host: nothing to paint, and that
         * is not a failure (§9). The record above is still the answer. */
        osr_infof("no wallpaper setter (headless) - recorded %s", img);
    }
}

#endif /* _WIN32 */

void osr_wallpaper_record(const char *img) {
    Str dir, file, line;

    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/.config/osr", (const char *)NULL);
    osr_mkdir_p(str_text(&dir));

    /* A bare path on a line, because non-shell consumers read this file (a
     * lock screen, a bar, Proteus). The state file carries the same value
     * keyed by theme, which is what survives a theme switch. */
    str_init(&file);
    str_add(&file, str_text(&dir), dir.len);
    str_addz(&file, "/wallpaper");
    str_init(&line);
    str_addzz(&line, img, "\n", (const char *)NULL);
    write_as_user(str_text(&file), str_text(&line), line.len);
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

/* seen_basename -- the `case "$seen" in *"|$b"*)` dedup, kept as the same
 * pipe-delimited string so a basename containing a pipe behaves identically. */
static int seen_basename(const Str *seen, const char *base) {
    Str needle;
    int found = 0;
    size_t i;

    str_init(&needle);
    str_addzz(&needle, "|", base, (const char *)NULL);
    for (i = 0; i + needle.len <= seen->len && !found; i++)
        if (memcmp(str_text(seen) + i, str_text(&needle), needle.len) == 0)
            found = 1;
    str_free(&needle);
    return found;
}

void osr_wallpaper_library(Str *out) {
    Str seen, theme, pat, base;
    size_t pos = 0;
    Line l;

    str_initv(&seen, &base, (Str *)NULL);

    str_init(&theme);
    osr_theme_wallpapers(&theme, osr_mod_theme_dir());
    while (next_line(str_text(&theme), theme.len, &pos, &l)) {
        Str path;
        str_init(&path);
        str_add(&path, l.start, l.len);
        str_reset(&base);
        base_of(&base, str_text(&path));
        str_addc(&seen, '|');
        str_add(&seen, str_text(&base), base.len);
        str_add(out, str_text(&path), path.len);
        str_addc(out, '\n');
        str_free(&path);
    }
    str_free(&theme);

    /* ~/Pictures/Wallpapers is where every image ever applied was copied, so
     * this half accretes into a library across themes. */
    str_init(&pat);
    str_addzz(&pat, osr_mod_home(), "/Pictures/Wallpapers", (const char *)NULL);
    {
        Str names;
        size_t lpos = 0;
        Line line;
        str_init(&names);
        osr_list_dir(&names, str_text(&pat), NULL, NULL);
        while (next_line(str_text(&names), names.len, &lpos, &line)) {
            Str full;
            str_init(&full);
            str_addzz(&full, str_text(&pat), "/", (const char *)NULL);
            str_add(&full, line.start, line.len);
            if (osr_is_image(str_text(&full))) {
                str_reset(&base);
                base_of(&base, str_text(&full));
                if (!seen_basename(&seen, str_text(&base))) {
                    str_addc(&seen, '|');
                    str_add(&seen, str_text(&base), base.len);
                    str_add(out, str_text(&full), full.len);
                    str_addc(out, '\n');
                }
            }
            str_free(&full);
        }
        str_free(&names);
    }
    str_freev(&pat, &base, &seen, (Str *)NULL);
}

/* absolute -- the `cd -- "$(dirname)" && pwd`/basename dance the shell did to
 * turn a relative pick into the absolute path every consumer stores. */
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

void osr_choose_wallpaper(Str *out, const char *path) {
    Str src, installed;
    int saved_stdout;

    if (!osr_is_image(path)) osr_die("not an image: %s", path);

    str_init(&src);
    absolute(&src, path);

    /* Keyed by theme on purpose: a wallpaper is part of how a theme looks, so
     * nord -> gruvbox -> nord must bring back the image picked for nord. */
    if (*osr_mod_theme() != '\0') {
        Str key;
        str_init(&key);
        str_addzz(&key, "wallpaper.", osr_mod_theme(), (const char *)NULL);
        (void)osr_state_set(str_text(&key), str_text(&src));
        str_free(&key);
    }

    str_init(&installed);
    osr_install_wallpaper_file(&installed, str_text(&src));
    str_free(&src);

    /* This function's stdout IS its answer, so the record's and the setter's
     * logging is moved to stderr for the duration: a "no wallpaper setter"
     * line landing in a caller's `$( )` would corrupt the path it asked for. */
    saved_stdout = dup(1);
    fflush(stdout);
    if (dup2(2, 1) >= 0) {
        osr_wallpaper_record(str_text(&installed));
        osr_wallpaper_set_live(str_text(&installed));
        fflush(stdout);
    }
    if (saved_stdout >= 0) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
    }

    str_reset(out);
    str_add(out, str_text(&installed), installed.len);
    str_free(&installed);
}

/* --- the command -----------------------------------------------------------
 */

static int config_usage(void) {
    fputs("usage: osr config <subcommand> [args]\n\n", stderr);
    fputs("  seed-once <src> <dst>            copy only when dst is absent\n",
          stderr);
    fputs("  seed-empty <dst>                 create it empty when absent\n",
          stderr);
    fputs("  zsh-loader <rc-dir> <zshrc>      own the rc.d loader block\n",
          stderr);
    fputs("  zsh-zshenv <zshenv>              own the .zshenv block\n", stderr);
    fputs("  xprofile-loader <dir> <file>     own the .xprofile loader block\n",
          stderr);
    fputs(
        "  json <base> <fragment> <dst>     base with the rice's keys merged over it\n",
        stderr);
    fputs(
        "  starship <base> <palette> <dst>  base body plus the rice palette\n",
        stderr);
    fputs(
        "  foot-palette <src> <dst>         palette, section names per foot version\n",
        stderr);
    fputs(
        "  alacritty <src> <dst>            config, [general] per alacritty version\n",
        stderr);
    fputs(
        "  apply <name>                     a theme's config/<name> dir into ~/.config\n",
        stderr);
    fputs(
        "  mozilla-profiles <root>          every profile dir, one per line\n",
        stderr);
    fputs(
        "  mozilla <root> <user.js> <userChrome.css>   the layer into each profile\n",
        stderr);
    fputs("  is-image <path>                  exit 0 when it is one\n", stderr);
    fputs(
        "  wallpapers [theme-dir]           the theme's images, one per line\n",
        stderr);
    fputs(
        "  wallpaper                        the wallpaper this theme should use\n",
        stderr);
    fputs(
        "  install-wallpaper                install it, print where it landed\n",
        stderr);
    fputs(
        "  install-wallpaper-file <src>     install one image into the library\n",
        stderr);
    fputs(
        "  wallpaper-layer <src> <dst>      a layer with {{WALLPAPER_PATH}} filled in\n",
        stderr);
    fputs("  wallpaper-record <path>          write it down (file + state)\n",
          stderr);
    fputs(
        "  wallpaper-set <path>             hand it to the session's setter\n",
        stderr);
    fputs("  apply-wallpaper                  install + record + paint\n",
          stderr);
    fputs("  wallpaper-library                every image the user can pick\n",
          stderr);
    fputs("  choose-wallpaper <path>          make it this theme's wallpaper\n",
          stderr);
    return 2;
}

/* print_path -- run one of the "yields a path" entry points and print what it
 * yielded, newline and all if it produced one. */
static int print_path(void (*fn)(Str *)) {
    Str out;
    str_init(&out);
    fn(&out);
    out_flush(&out);
    str_free(&out);
    return 0;
}

int osr_config_main(int argc, char **argv) {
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
    if (strcmp(argv[1], "mozilla-profiles") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_mozilla_profiles(&out, argv[2]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "mozilla") == 0 && argc == 5)
        return osr_install_mozilla_layer(argv[2], argv[3], argv[4]) ? 0 : 1;

    /* The wallpaper family. The ones that yield a path print it WITHOUT a
     * trailing newline, because every shell caller read them through `$( )`
     * and then used the result as a path. */
    if (strcmp(argv[1], "is-image") == 0 && argc == 3)
        return osr_is_image(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "wallpapers") == 0 && (argc == 2 || argc == 3)) {
        Str out;
        str_init(&out);
        osr_theme_wallpapers(&out, argc == 3 ? argv[2] : osr_mod_theme_dir());
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "wallpaper") == 0 && argc == 2)
        return print_path(osr_theme_wallpaper);
    if (strcmp(argv[1], "install-wallpaper") == 0 && argc == 2)
        return print_path(osr_install_wallpaper);
    if (strcmp(argv[1], "install-wallpaper-file") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_install_wallpaper_file(&out, argv[2]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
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
    if (strcmp(argv[1], "choose-wallpaper") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_choose_wallpaper(&out, argv[2]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    return config_usage();
}
