/* lib/state.c -- what is currently applied: `osr state` and the in-process
 * calls lib/cmds.h declares.
 *
 * ~/.config/osr/state.yaml, a flat mapping of scalars plus the `modules` list.
 * Small on purpose: the few answers something outside the installer needs
 * (rice, theme, wallpaper, applied). It is user-owned data, not config: a
 * missing or corrupt file is never fatal: every reader degrades to "unknown",
 * and the first write keeps a corrupt one as state.yaml.bad.
 *
 * Subcommands:
 *
 *   file                  the path, no trailing newline
 *   get <key>             the value, "" when unset or the file is missing
 *   set <k> <v>           write one key, preserving the others
 *   compose <k> <v>       the WHOLE new file, to stdout (what `set` writes)
 *   installed             the modules recorded as installed, one per line
 *   installed add <name>  record one (idempotent)
 *
 * The file belongs to the account being riced, not to whoever runs the
 * installer (§8): written as root it would be a root-owned file in the user's
 * config dir, so a write drops to $OSR_USER when this is another account.
 *
 * A key is matched literally, not as a regular expression: `wallpaper.nord` is
 * a real key (lib/config.c) in a file that may also hold `wallpaperXnord`.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "module.h"
#include "cmds.h"

#include "../thirdparty/yaml.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>
#endif

/* state_path -- "$OSR_HOME/.config/osr/state.yaml": the riced account's home
 * (osr_home), not the runner's, which is also what an elevated Windows run
 * needs. `.config` on Windows too, where this rice puts its other configs. */
static void state_path(Str *out) {
    str_addzz(out, osr_home(), "/.config/osr/state.yaml", (const char *)NULL);
}

/* legacy_path -- the flat `key=value` file state.yaml replaced. Read when the
 * YAML is not there yet and deleted by the first write, so a machine riced
 * before keeps its rice, theme and wallpaper across the upgrade. */
static void legacy_path(Str *out) {
    str_addzz(out, osr_home(), "/.config/osr/state", (const char *)NULL);
}

/* key_match -- the offset of the value when line assigns `key` (just past the
 * '='), else 0. The `key=value` shape is the in-memory one load() flattens
 * the YAML into, not the file's. */
static size_t key_match(const Line *line, const char *key, size_t key_len) {
    if (line->len < key_len + 1) return 0;
    if (memcmp(line->start, key, key_len) != 0) return 0;
    if (line->start[key_len] != '=') return 0;
    return key_len + 1;
}

/* load_legacy -- the pre-YAML file appended to kv, newline-terminated and
 * without CRs (a Windows-written file ends its lines CRLF); 0 when there is
 * none. */
static int load_legacy(Str *kv) {
    Str path;
    char *buf;
    size_t len, i;

    str_init(&path);
    legacy_path(&path);
    buf = slurp(str_text(&path), &len);
    str_free(&path);
    if (buf == NULL) return 0;
    for (i = 0; i < len; i++)
        if (buf[i] != '\r') str_addc(kv, buf[i]);
    if (kv->len > 0 && str_text(kv)[kv->len - 1] != '\n') str_addc(kv, '\n');
    free(buf);
    return 1;
}

/* load -- the state file as `key=value` lines into kv and the module names,
 * one per line, into mods; either may be NULL. Parsed, not read by line: the
 * file gets hand-edited. Nested mappings are skipped, not flattened. 0 when it
 * stopped at a syntax error, with only what stands above it read. */
static int load(Str *kv, Str *mods) {
    /* Over 40 lines: one switch over the parser events, sharing its state. */
    yaml_parser_t parser;
    yaml_event_t ev;
    Str path, key;
    FILE *f;
    int depth = 0;    /* nesting inside the document */
    int want_key = 0; /* the next root-level scalar names a key */
    int in_mods = 0;
    int done = 0;

    str_init(&path);
    state_path(&path);
    f = fopen(str_text(&path), "rb");
    str_free(&path);
    if (f == NULL) {
        if (kv != NULL) (void)load_legacy(kv);
        return 1;
    }

    if (!yaml_parser_initialize(&parser)) {
        fclose(f);
        return 0;
    }
    yaml_parser_set_input_file(&parser, f);
    str_init(&key);

    while (!done && yaml_parser_parse(&parser, &ev)) {
        switch (ev.type) {
        case YAML_MAPPING_START_EVENT:
            depth++;
            want_key = (depth == 1);
            break;
        case YAML_MAPPING_END_EVENT:
            depth--;
            want_key = (depth == 1);
            break;
        case YAML_SEQUENCE_START_EVENT:
            if (depth == 1 && !want_key && key.len == 7
                && memcmp(str_text(&key), "modules", 7) == 0)
                in_mods = 1;
            depth++;
            break;
        case YAML_SEQUENCE_END_EVENT:
            depth--;
            if (depth == 1) {
                in_mods = 0;
                want_key = 1;
            }
            break;
        case YAML_SCALAR_EVENT: {
            const char *v = (const char *)ev.data.scalar.value;
            size_t n = ev.data.scalar.length;
            if (in_mods && depth == 2) {
                if (mods != NULL && n > 0) {
                    str_add(mods, v, n);
                    str_addc(mods, '\n');
                }
            } else if (depth == 1 && want_key) {
                str_reset(&key);
                str_add(&key, v, n);
                want_key = 0;
            } else if (depth == 1) {
                /* A newline would break the line shape, so it ends the
                 * value: a hand edit loses its tail, not the next key.
                 * Trailing blanks are never part of a value: the parser
                 * folds a CR quoted from a CRLF file into a space. */
                if (kv != NULL && key.len > 0) {
                    const char *nl = (const char *)memchr(v, '\n', n);
                    if (nl != NULL) n = (size_t)(nl - v);
                    while (n > 0
                           && (v[n - 1] == ' ' || v[n - 1] == '\t'
                               || v[n - 1] == '\r'))
                        n--;
                    str_add(kv, str_text(&key), key.len);
                    str_addc(kv, '=');
                    str_add(kv, v, n);
                    str_addc(kv, '\n');
                }
                want_key = 1;
            }
            break;
        }
        case YAML_STREAM_END_EVENT: done = 1; break;
        default: break;
        }
        yaml_event_delete(&ev);
    }
    str_free(&key);
    yaml_parser_delete(&parser);
    fclose(f);
    return done;
}

/* keep_broken -- before a state.yaml that does not parse is written over:
 * a copy of it beside it, since the new file holds only what stood above the
 * mistake. 0 when the copy failed, and then nothing may be written over it. */
static int keep_broken(void) {
    Str path, kept;
    int ok = 1;

    str_initv(&path, &kept, (Str *)NULL);
    state_path(&path);
    str_setz(&kept, str_text(&path), ".bad", (const char *)NULL);
    if (file_exists(str_text(&path))) { /* a device has nothing to keep */
        ok = osr_cp(str_text(&path), str_text(&kept), 0);
        osr_warnf(ok ? "%s has a syntax error: kept as %s, and what follows "
                       "the error is no longer recorded"
                     : "%s has a syntax error and cannot be kept as %s: not "
                       "writing over it",
                  str_text(&path), str_text(&kept));
    }
    str_freev(&path, &kept, (Str *)NULL);
    return ok;
}

/* emit -- the whole file from the `key=value` lines and the module names,
 * appended to out. Plain text while the read side is a parser: every value
 * goes out double-quoted, which has one escaping rule and no layout choice to
 * get wrong. Comments in a hand-edited file do not survive (libyaml does not
 * report them), so the header is put back on every write. */
static void emit(Str *out, const Str *kv, const Str *mods) {
    size_t pos = 0;
    Line l;

    str_addz(
        out,
        "# os-rice state -- what is applied to this machine, and what is\n"
        "# installed on it. Written by `osr install`, `osr theme` and\n"
        "# `osr module <name>`; read by all three.\n"
        "#\n"
        "# `modules` is the set a theme apply repaints: a rice manifest says\n"
        "# what a rice SHIPS, this says what is really here. Safe to hand-edit\n"
        "# -- drop a line to stop repainting that app, add one to start.\n");

    while (next_line(str_text(kv), kv->len, &pos, &l)) {
        size_t i;
        size_t at = 0;
        if (l.len == 0) continue;
        while (at < l.len && l.start[at] != '=') at++;
        if (at == 0 || at == l.len) continue; /* no key, or no '=' */
        str_add(out, l.start, at);
        str_addz(out, ": \"");
        for (i = at + 1; i < l.len; i++) {
            if (l.start[i] == '\\' || l.start[i] == '"') str_addc(out, '\\');
            str_addc(out, l.start[i]);
        }
        str_addz(out, "\"\n");
    }

    if (mods == NULL || mods->len == 0) return;
    str_addz(out, "modules:\n");
    pos = 0;
    while (next_line(str_text(mods), mods->len, &pos, &l)) {
        if (l.len == 0) continue;
        str_addz(out, "  - ");
        str_add(out, l.start, l.len);
        str_addc(out, '\n');
    }
}

/* state_lookup -- the value of the last `key` entry into value; 1 when there
 * was one. *had_newline says whether its line ended in a newline, which is
 * false only for the last line of a legacy file that ended without one. */
static int state_lookup(const char *key, Str *value, int *had_newline) {
    Str kv;
    size_t pos = 0;
    size_t key_len = strlen(key);
    Line line;
    int found = 0;

    *had_newline = 0;
    str_init(&kv);
    (void)load(&kv, NULL);

    while (next_line(str_text(&kv), kv.len, &pos, &line)) {
        size_t at = key_match(&line, key, key_len);
        if (at == 0) continue;
        value->len = 0;
        str_add(value, line.start + at, line.len - at);
        found = 1;
        *had_newline = line.had_newline;
    }
    str_free(&kv);
    return found;
}

void osr_state_get(Str *out, const char *key) {
    int nl;
    str_reset(out);
    (void)state_lookup(key, out, &nl);
}

/* cmd_get -- `osr state get <key>`: the value on stdout, newline included
 * when its line had one, nothing when unset. Always exit status 0. */
static int cmd_get(const char *key) {
    Str value;
    int nl = 0;

    str_init(&value);
    if (state_lookup(key, &value, &nl)) {
        if (nl) str_addc(&value, '\n');
        out_flush(&value);
    }
    str_free(&value);
    return 0;
}

/* compose -- the whole new file with key set to value, appended to out: every
 * other key as it stands, then this one, then the modules untouched. A
 * rewritten key moves to the end, so the file records the order of writes. 0
 * when the file as it stands has a syntax error. */
static int compose(Str *out, const char *key, const char *value) {
    Str kv, mods, body;
    size_t pos = 0;
    size_t key_len = strlen(key);
    Line line;
    int whole;

    str_initv(&kv, &mods, &body, (Str *)NULL);
    whole = load(&kv, &mods);

    while (next_line(str_text(&kv), kv.len, &pos, &line)) {
        if (line.len == 0) continue;
        if (key_match(&line, key, key_len) != 0) continue;
        str_add(&body, line.start, line.len);
        str_addc(&body, '\n');
    }
    str_addzz(&body, key, "=", value, "\n", (const char *)NULL);

    emit(out, &body, &mods);
    str_freev(&body, &mods, &kv, (Str *)NULL);
    return whole;
}

/* cmd_compose -- `osr state compose <key> <value>`: compose's file on stdout.
 * Always exit status 0. */
static int cmd_compose(const char *key, const char *value) {
    Str out;
    str_init(&out);
    (void)compose(&out, key, value);
    out_flush(&out);
    str_free(&out);
    return 0;
}

#ifndef _WIN32
/* need_sudo -- 1 when $OSR_USER is set and this process runs as another
 * account. */
static int need_sudo(void) {
    const char *want = osr_mod_user();
    struct passwd *pw;
    if (*want == '\0') return 0;
    pw = getpwuid(getuid());
    if (pw == NULL || pw->pw_name == NULL) return 1;
    return strcmp(pw->pw_name, want) != 0;
}
#endif

/* move_over -- rename from onto to, replacing it, as the account being riced;
 * 1 on success. */
static int move_over(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    if (need_sudo()) {
        char *mv[5];
        mv[0] = (char *)"mv";
        mv[1] = (char *)"-f";
        mv[2] = (char *)from;
        mv[3] = (char *)to;
        mv[4] = NULL;
        return osr_run_user(mv) == 0;
    }
    return rename(from, to) == 0;
#endif
}

/* write_new -- content into path, creating dir, as the account being riced;
 * 1 on success. On Windows there is no identity to drop to: an elevated run
 * is another process, already pointed at the riced profile by osr_home. */
static int write_new(const char *path, const char *dir, const Str *content) {
    FILE *fp;
    int ok;

#ifndef _WIN32
    if (need_sudo()) {
        ok = osr_mkdir_p(dir);
        return osr_write_user(path, str_text(content)) && ok;
    }
#endif
    if (!osr_mkdir_parents(dir)) return 0;
    fp = fopen(path, "wb");
    if (fp == NULL) return 0;
    ok = fwrite(str_text(content), 1, content->len, fp) == content->len;
    if (fclose(fp) != 0) ok = 0; /* a full disk shows at the flush */
    return ok;
}

/* write_state -- content as path through a file beside it, renamed over it
 * once it is whole: a full disk or a killed run leaves the old one. */
static int write_state(const char *path, const char *dir, const Str *content) {
    Str fresh;
    int ok;

    str_init(&fresh);
    str_setz(&fresh, path, ".new", (const char *)NULL);
    ok = write_new(str_text(&fresh), dir, content)
         && move_over(str_text(&fresh), path);
    str_free(&fresh);
    return ok;
}

/* remove_as_user -- delete path as the account being riced: root unlinking
 * under $HOME is a privilege this does not need. A failure is ignored. */
static void remove_as_user(const char *path) {
#ifndef _WIN32
    if (need_sudo()) {
        char *rm[4];
        rm[0] = (char *)"rm";
        rm[1] = (char *)"-f";
        rm[2] = (char *)path;
        rm[3] = NULL;
        (void)osr_run_user(rm);
        return;
    }
#endif
    (void)remove(path);
}

/* write_state_file -- content as state.yaml, then the legacy file removed,
 * only once the new file is on disk: a stale `state` beside it would give an
 * older binary a second answer. 1 on success. */
static int write_state_file(const Str *content) {
    Str path;
    char dir[OSR_PATH_MAX];
    int ok;

    str_init(&path);
    state_path(&path);
    osr_dirname(str_text(&path), dir, sizeof(dir));
    ok = write_state(str_text(&path), dir, content);
    str_free(&path);

    if (ok) {
        Str old;
        str_init(&old);
        legacy_path(&old);
        if (file_exists(str_text(&old))) remove_as_user(str_text(&old));
        str_free(&old);
    }
    return ok;
}

int osr_state_set(const char *key, const char *value) {
    Str content;
    int ok;

    str_init(&content);
    ok = compose(&content, key, value) || keep_broken();
    ok = ok && write_state_file(&content);
    str_free(&content);
    return ok;
}

void osr_installed_get(Str *out) { (void)load(NULL, out); }

int osr_installed_add(const char *name) {
    Str kv, mods, content;
    size_t pos = 0;
    size_t nlen;
    Line l;
    int ok, whole;

    if (name == NULL || name[0] == '\0') return 1;
    nlen = strlen(name);

    str_initv(&kv, &mods, &content, (Str *)NULL);
    whole = load(&kv, &mods);
    while (next_line(str_text(&mods), mods.len, &pos, &l)) {
        if (l.len == nlen && memcmp(l.start, name, nlen) == 0) {
            str_freev(&kv, &mods, &content, (Str *)NULL);
            return 1;
        }
    }
    str_addzz(&mods, name, "\n", (const char *)NULL);

    if (!whole) whole = keep_broken();
    emit(&content, &kv, &mods);
    ok = whole && write_state_file(&content);
    str_freev(&kv, &mods, &content, (Str *)NULL);
    return ok;
}

/* usage -- `osr state`'s usage on stderr; returns exit status 2. */
static int usage(void) {
    fputs("usage: osr state <subcommand> [args]\n\n", stderr);
    fputs(
        "  file                  path to the state file (no trailing newline)\n",
        stderr);
    fputs("  get <key>             the value, \"\" when unset\n", stderr);
    fputs("  set <key> <value>     write one key, preserving the others\n",
          stderr);
    fputs("  compose <key> <value> the whole new file, to stdout\n", stderr);
    fputs(
        "  installed             the modules recorded as installed, one per line\n",
        stderr);
    fputs("  installed add <name>  record one (idempotent)\n", stderr);
    return 2;
}

int osr_state_main(int argc, char **argv) {
    if (argc < 2) return usage();

    if (strcmp(argv[1], "file") == 0 && argc == 2) {
        Str path;
        str_init(&path);
        state_path(&path);
        out_flush(&path);
        str_free(&path);
        return 0;
    }
    if (strcmp(argv[1], "get") == 0 && argc == 3) return cmd_get(argv[2]);
    if (strcmp(argv[1], "set") == 0 && argc == 4)
        return osr_state_set(argv[2], argv[3]) ? 0 : 1;
    if (strcmp(argv[1], "compose") == 0 && argc == 4)
        return cmd_compose(argv[2], argv[3]);
    if (strcmp(argv[1], "installed") == 0 && argc == 2) {
        Str list;
        str_init(&list);
        osr_installed_get(&list);
        out_flush(&list);
        str_free(&list);
        return 0;
    }
    if (strcmp(argv[1], "installed") == 0 && argc == 4
        && strcmp(argv[2], "add") == 0)
        return osr_installed_add(argv[3]) ? 0 : 1;
    return usage();
}
