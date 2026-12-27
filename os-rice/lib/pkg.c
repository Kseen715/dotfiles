/* lib/pkg.c -- name resolution through lib/pkgmap/, and the installer behind
 * every method a row can name.
 *
 * The MAP is shared: one row format, one @facet ranking, one resolution order
 * over lib/pkgmap/<OSR_PKG>.map, where OSR_PKG is apt, dnf, pacman, apk,
 * xbps, portage, termux, or `windows` (rows naming scoop/choco/winget ids).
 *
 * The DISPATCH differs:
 *
 *   POSIX    the native manager installs every native row in one command,
 *            then the provider rows run in manifest order: script: (a piped
 *            installer), cargo: (a crate), aur: (paru/yay), source: (a
 *            builder in lib/build.c). Native first: it carries the
 *            downloaders and toolchains a provider row may need.
 *   Windows  each row names ONE provider and that provider is used: scoop,
 *            choco or winget by id, source: or script:. No batch and no
 *            fallback chain: falling through to another manager crosses a
 *            trust boundary (lib/pkgmap/windows.map says why).
 *
 * `osr pkg <verb>` exposes the verbs on both, which is what
 * test/unit_c/pkg_test.c drives over a stubbed PATH.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#define _XOPEN_SOURCE 700
#endif

#include "common.h"
#include "cmds.h"
#include "module.h"
#include "fetch.h"
#include "build.h"
#include "buildkit.h"
#include "ui.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "elevate.h"
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* EXE -- the suffix of a program's file. */
#ifdef _WIN32
#define EXE ".exe"
#else
#define EXE ""
#endif

/* --- packages ------------------------------------------------------------- */

/* row_rhs -- the value half of a pkgmap row, given the text just past the '=':
 * a trailing ` # comment` dropped (the space before # is required, so `a#b`
 * survives) and both ends trimmed. */
static void row_rhs(Str *out, const char *p, size_t remain) {
    size_t i;
    size_t end = remain;
    for (i = 0; i + 1 < remain; i++) {
        if (is_space(p[i]) && p[i + 1] == '#') {
            end = i;
            break;
        }
    }
    while (end > 0 && is_space(p[end - 1])) end--;
    for (i = 0; i < end && is_space(p[i]); i++) { /* ltrim */
    }
    str_add(out, p + i, end - i);
}

/* map_lookup -- one pkgmap row: `^[[:space:]]*<key>[[:space:]]*=`, then the
 * right-hand side per row_rhs. */
static int map_lookup(Str *out, const char *map_path, const char *key) {
    char *buf;
    size_t len;
    size_t pos = 0;
    Line line;
    int found = 0;

    buf = slurp(map_path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        const char *p = line.start;
        size_t remain = line.len;
        size_t klen = strlen(key);
        while (remain > 0 && is_space(*p)) {
            p++;
            remain--;
        }
        if (remain <= klen || strncmp(p, key, klen) != 0) continue;
        p += klen;
        remain -= klen;
        while (remain > 0 && is_space(*p)) {
            p++;
            remain--;
        }
        if (remain == 0 || *p != '=') continue;
        p++;
        remain--;
        row_rhs(out, p, remain);
        found = 1;
    }
    free(buf);
    return found;
}

/* ver_match -- does <ver> satisfy a comparison facet (`<=3.20`, `<3.22`,
 * `>=0.66`, `>13`)? Anything not starting with an operator is not a range, so
 * a plain `name@3.20` key is never mistaken for one. */
static int ver_match(const char *ver, const char *expr) {
    int op; /* 0 '<'   1 "<="   2 '>'   3 ">=" */
    int c;

    if (expr[0] == '<') {
        op = expr[1] == '=' ? 1 : 0;
        expr += op == 1 ? 2 : 1;
    } else if (expr[0] == '>') {
        op = expr[1] == '=' ? 3 : 2;
        expr += op == 3 ? 2 : 1;
    } else {
        return 0;
    }
    if (*expr == '\0') return 0;
    c = osr_ver_cmp(ver, expr);
    switch (op) {
    case 0: return c < 0;
    case 1: return c <= 0;
    case 2: return c > 0;
    default: return c >= 0;
    }
}

/* map_lookup_range -- the first `name@<op><ver>` row in this file whose
 * comparison holds for <ver>. Ranges cannot be ordered by specificity the way
 * exact keys can, so file order is the tie-break. */
static int map_lookup_range(Str *out, const char *map_path, const char *name,
                            const char *ver) {
    /* Over 40 lines: a byte-level row parser, operator before version. */
    char *buf;
    size_t len;
    size_t pos = 0;
    Line line;
    int found = 0;
    size_t nlen = strlen(name);

    buf = slurp(map_path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        const char *p = line.start;
        size_t remain = line.len;
        Str expr;

        while (remain > 0 && is_space(*p)) {
            p++;
            remain--;
        }
        if (remain <= nlen + 1 || strncmp(p, name, nlen) != 0 || p[nlen] != '@')
            continue;
        p += nlen + 1;
        remain -= nlen + 1;
        if (remain == 0 || (*p != '<' && *p != '>')) continue;
        /* The comparison facet: the operator, then the version. Stopping at the
         * first '=' the way the row separator is normally found would cut
         * `<=3.22` down to `<`, so the operator is consumed first and only
         * digits and dots after it. */
        str_init(&expr);
        str_addc(&expr, *p);
        p++;
        remain--;
        if (remain > 0 && *p == '=') {
            str_addc(&expr, *p);
            p++;
            remain--;
        }
        while (remain > 0 && ((*p >= '0' && *p <= '9') || *p == '.')) {
            str_addc(&expr, *p);
            p++;
            remain--;
        }
        while (remain > 0 && is_space(*p)) {
            p++;
            remain--;
        }
        if (remain > 0 && *p == '=' && ver_match(ver, str_text(&expr))) {
            row_rhs(out, p + 1, remain - 1);
            found = 1;
        }
        str_free(&expr);
    }
    free(buf);
    return found;
}

/* map_path -- lib/pkgmap/<manager>.map for which 0, any.map for which 1. */
static void map_path(Str *map, int which) {
    str_setz(map, env_str("OSR_LIB", "lib"), "/pkgmap/",
             which == 0 ? osr_mod_pkg() : "any", ".map", (const char *)NULL);
}

/* find_row -- the row for key, in <manager>.map then any.map, appended to
 * out. Not any.map on Windows: its rows name Linux builders and scripts, and a
 * name with no windows.map row is a gap to fix. With key NULL, the first
 * `name@<op><ver>` row that ver satisfies. 1 when a row was found. */
static int find_row(Str *out, const char *key, const char *name,
                    const char *ver) {
    int maps = strcmp(osr_mod_pkg(), "windows") == 0 ? 1 : 2;
    Str map;
    int which;
    int found = 0;

    str_init(&map);
    for (which = 0; !found && which < maps; which++) {
        map_path(&map, which);
        if (key != NULL)
            found = map_lookup(out, str_text(&map), key);
        else
            found = map_lookup_range(out, str_text(&map), name, ver);
    }
    str_free(&map);
    return found;
}

/* find_facet -- find_row for `name@facet`; 0 when facet is NULL. */
static int find_facet(Str *out, const char *name, const char *facet) {
    Str key;
    int found;

    if (facet == NULL) return 0;
    str_init(&key);
    str_setz(&key, name, "@", facet, (const char *)NULL);
    found = find_row(out, str_text(&key), NULL, NULL);
    str_free(&key);
    return found;
}

/* find_prefixes -- find_facet for each dotted prefix of version, longest
 * first: 3.21.3 tries 3.21, then 3. */
static int find_prefixes(Str *out, const char *name, const char *version) {
    size_t len = version != NULL ? strlen(version) : 0;
    Str prefix;
    int found = 0;

    str_init(&prefix);
    while (!found && len > 0) {
        while (len > 0 && version[len - 1] != '.') len--;
        if (len == 0) break;
        len--; /* the dot */
        str_reset(&prefix);
        str_add(&prefix, version, len);
        found = find_facet(out, name, str_text(&prefix));
    }
    str_free(&prefix);
    return found;
}

void osr_pkgmap_resolve(Str *out, const char *name) {
    const char *codename = env_str("OSR_CODENAME", NULL);
    const char *version = env_str("OSR_VERSION_ID", NULL);
    const char *arch = env_str("OSR_ARCH", NULL);

    /* Most specific first (§1a):
     *
     *   name@trixie    codename      exact
     *   name@3.21.3    version_id    exact
     *   name@3.21      version_id    dotted prefix, longest first (then name@3)
     *   name@<=3.21    version_id    comparison, first matching row wins
     *   name@x86_64    arch          exact
     *   name           -             the bare row
     *
     * and with no row, the app's own release (OSR_RELEASE, lib/module.h), or
     * the name itself. */
    if (find_facet(out, name, codename) || find_facet(out, name, version)
        || find_prefixes(out, name, version)
        || (version != NULL && find_row(out, NULL, name, version))
        || find_facet(out, name, arch) || find_row(out, name, NULL, NULL))
        return;
    if (osr_build_app(name)) str_addz(out, "source:provide_");
    str_addz(out, name);
}

/* --- what a row's right-hand side says ------------------------------------
 *
 * A resolved spec names its install method as a `<method>:` prefix, and each
 * method owns its idempotency probe: "is it installed" has another answer for
 * a crate, an AUR package, a piped installer and a winget id. No prefix is a
 * native package name, or several (§1). scoop/choco/winget are recognised on
 * both systems, so a row in the wrong map is an unknown method rather than a
 * package named "winget:Something".
 */

/* Method -- the install method a spec's prefix names. */
typedef enum {
    M_NATIVE = 0,
    M_SCRIPT,
    M_SOURCE,
    M_CARGO,
    M_AUR,
    M_SCOOP,
    M_CHOCO,
    M_WINGET,
    M_OTHER
} Method;

/* spec_method -- the method rhs's prefix names: M_NATIVE without one (a URL's
 * "http" is none), M_OTHER for one this file does not know. */
static Method spec_method(const char *rhs) {
    if (strncmp(rhs, "script:", 7) == 0) return M_SCRIPT;
    if (strncmp(rhs, "source:", 7) == 0) return M_SOURCE;
    if (strncmp(rhs, "cargo:", 6) == 0) return M_CARGO;
    if (strncmp(rhs, "aur:", 4) == 0) return M_AUR;
    if (strncmp(rhs, "scoop:", 6) == 0) return M_SCOOP;
    if (strncmp(rhs, "choco:", 6) == 0) return M_CHOCO;
    if (strncmp(rhs, "winget:", 7) == 0) return M_WINGET;
    /* repo:, tarball:, brew:, flatpak: are named in DESIGN.md but not
     * implemented yet. */
    if (strchr(rhs, ':') != NULL && strncmp(rhs, "http", 4) != 0)
        return M_OTHER;
    return M_NATIVE;
}

/* spec_arg -- the text after the method tag, a pointer into rhs. */
static const char *spec_arg(const char *rhs) {
    const char *p = strchr(rhs, ':');
    return p != NULL ? p + 1 : rhs;
}

const char *osr_pkg_module(const char *spec) {
    static const char *const rows[][2] = {
        { "cargo:", "rust" },
#ifndef _WIN32 /* there the builder brings rustup with its packages */
        { "source:provide_wezterm", "rust" },
        { "source:provide_proteus", "rust" },
#endif
        { "aur:", "paru" },
    };
    size_t i;

    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        if (strncmp(spec, rows[i][0], strlen(rows[i][0])) == 0)
            return rows[i][1];
    return NULL;
}

/* have_tool_of -- is what spec installs through already here? A builder wants
 * the riced user's own cargo; a cargo: row takes any. */
static int have_tool_of(const char *spec) {
    Str cargo;
    int have;

#ifndef _WIN32
    if (strncmp(spec, "aur:", 4) == 0) return *osr_pkg_aur_helper() != '\0';
#endif
    if (strncmp(spec, "cargo:", 6) == 0 && osr_have_cmd("cargo")) return 1;
    str_init(&cargo);
    str_setz(&cargo, osr_mod_home(), "/.cargo/bin/cargo", EXE,
             (const char *)NULL);
    have = file_exists(str_text(&cargo));
    str_free(&cargo);
    return have;
}

/* run_needed_modules -- before names install: the module that provides cargo
 * or an AUR helper, where one of them comes that way and there is none yet.
 * Outside the install step, since a module has steps of its own. */
static void run_needed_modules(const char *const names[]) {
    Str spec;

    if (osr_theme_only()) return;
    str_init(&spec);
    for (; *names != NULL; names++) {
        const char *module;

        str_reset(&spec);
        osr_pkgmap_resolve(&spec, *names);
        module = osr_pkg_module(str_text(&spec));
        if (module == NULL || have_tool_of(str_text(&spec))
            || osr_pkg_installed(*names))
            continue;
        osr_infof("%s installs from %s: running the module %s first", *names,
                  str_text(&spec), module);
        (void)osr_module_run(module, 0);
    }
    str_free(&spec);
}

/* pkg_install_thunk -- osr_pkg_install over the names array at ctx. */
static int pkg_install_thunk(void *ctx) {
    return osr_pkg_install((const char *const *)ctx);
}

/* pkg_remove_thunk -- osr_pkg_remove over the names array at ctx. */
static int pkg_remove_thunk(void *ctx) {
    return osr_pkg_remove((const char *const *)ctx);
}

int osr_pkg_install_step(const char *desc, const char *const names[]) {
    run_needed_modules(names);
    return osr_step(desc, pkg_install_thunk, (void *)names);
}

int osr_pkg_install_words(const char *desc, const char *names) {
    char **argv = (char **)calloc(strlen(names) / 2 + 2, sizeof(char *));
    Str words;
    int ok;

    if (argv == NULL) osr_die_oom();
    str_init(&words);
    str_addz(&words, names);
    (void)osr_split_words(words.p, argv, 0);
    ok = osr_pkg_install_step(desc, (const char *const *)argv);
    str_free(&words);
    free(argv);
    return ok;
}

int osr_pkg_install_step_try(const char *desc, const char *const names[]) {
    run_needed_modules(names);
    return osr_step_try(desc, pkg_install_thunk, (void *)names);
}

int osr_pkg_remove_step(const char *desc, const char *const names[]) {
    return osr_step(desc, pkg_remove_thunk, (void *)names);
}

#ifndef _WIN32

int osr_pkg_native_installed(const char *pkg) {
    /* Over 40 lines: one probe per package manager. */
    const char *mgr = osr_mod_pkg();
    char *argv[6];

    if (strcmp(mgr, "apt") == 0 || strcmp(mgr, "termux") == 0) {
        /* Termux's `pkg` wraps apt; the database under both is dpkg's. */
        argv[0] = (char *)"dpkg";
        argv[1] = (char *)"-s";
        argv[2] = (char *)pkg;
        argv[3] = NULL;
    } else if (strcmp(mgr, "dnf") == 0) {
        argv[0] = (char *)"rpm";
        argv[1] = (char *)"-q";
        argv[2] = (char *)pkg;
        argv[3] = NULL;
    } else if (strcmp(mgr, "pacman") == 0) {
        argv[0] = (char *)"pacman";
        argv[1] = (char *)"-Q";
        argv[2] = (char *)pkg;
        argv[3] = NULL;
    } else if (strcmp(mgr, "apk") == 0) {
        argv[0] = (char *)"apk";
        argv[1] = (char *)"info";
        argv[2] = (char *)"-e";
        argv[3] = (char *)pkg;
        argv[4] = NULL;
    } else if (strcmp(mgr, "xbps") == 0) {
        argv[0] = (char *)"xbps-query";
        argv[1] = (char *)pkg;
        argv[2] = NULL;
    } else if (strcmp(mgr, "portage") == 0) {
        if (osr_have_cmd("qlist")) {
            argv[0] = (char *)"qlist";
            argv[1] = (char *)"-I";
            argv[2] = (char *)"-e";
            argv[3] = (char *)pkg;
            argv[4] = NULL;
        } else {
            argv[0] = (char *)"portageq";
            argv[1] = (char *)"has_version";
            argv[2] = (char *)"/";
            argv[3] = (char *)pkg;
            argv[4] = NULL;
        }
    } else {
        return 0;
    }
    return osr_run_quiet(argv) == 0;
}

int osr_pkg_installed(const char *name) {
    Str rhs, word;
    const char *p;
    char *argv[4];
    int ok = 1;

    str_initv(&rhs, &word, (Str *)NULL);
    osr_pkgmap_resolve(&rhs, name);
    p = str_text(&rhs);
    switch (spec_method(p)) {
    case M_AUR:
        argv[0] = (char *)"pacman";
        argv[1] = (char *)"-Q";
        argv[2] = (char *)spec_arg(p);
        argv[3] = NULL;
        ok = osr_run_quiet(argv) == 0;
        break;
    case M_SCRIPT:
    case M_SOURCE:
    case M_CARGO: ok = osr_have_cmd(name); break;
    default:
        while (ok && next_word(&p, &word))
            ok = osr_pkg_native_installed(str_text(&word));
        break;
    }
    str_freev(&rhs, &word, (Str *)NULL);
    return ok;
}

/* --- held / pinned packages (§2) -------------------------------------------
 *
 * A hold, an IgnorePkg, an exclude= or a package.mask entry is a decision the
 * user made: the package is skipped, and the run says so. A tool answers where
 * the manager has one (apt-mark); otherwise grep searches the config files.
 */

/* is_word_char -- grep's word constituents: [A-Za-z0-9_]. */
static int is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
           || (c >= '0' && c <= '9') || c == '_';
}

/* word_match -- grep -w: `word` appears in text delimited by non-word chars,
 * so a package name's `-` and `.` are delimiters. */
static int word_match(const char *text, const char *word) {
    size_t wl = strlen(word);
    const char *p = text;
    if (wl == 0) return 0;
    while ((p = strstr(p, word)) != NULL) {
        int lok = (p == text) || !is_word_char(p[-1]);
        int rok = !is_word_char(p[wl]);
        if (lok && rok) return 1;
        p++;
    }
    return 0;
}

/* line_match -- grep -x: one whole line of text equals word. */
static int line_match(const char *text, const char *word) {
    size_t pos = 0;
    Line line;
    size_t wl = strlen(word);
    while (next_line(text, strlen(text), &pos, &line)) {
        if (line.len == wl && memcmp(line.start, word, wl) == 0) return 1;
    }
    return 0;
}

/* uncommented -- is there any line here that is not a `#` comment? */
static int uncommented(const char *text) {
    size_t pos = 0;
    Line line;
    while (next_line(text, strlen(text), &pos, &line)) {
        const char *p = line.start;
        size_t n = line.len;
        while (n > 0 && is_space(*p)) {
            p++;
            n--;
        }
        if (n > 0 && *p != '#') return 1;
    }
    return 0;
}

/* native_held -- has the user held or pinned this real package name? */
static int native_held(const char *pkg) {
    /* Over 40 lines: one hold check per package manager. */
    const char *mgr = osr_mod_pkg();
    Str out;
    int held = 0;

    str_init(&out);
    if (strcmp(mgr, "apt") == 0 || strcmp(mgr, "termux") == 0) {
        char *argv[3];
        argv[0] = (char *)"apt-mark";
        argv[1] = (char *)"showhold";
        argv[2] = NULL;
        if (osr_run_capture(argv, &out)) held = line_match(str_text(&out), pkg);
    } else if (strcmp(mgr, "pacman") == 0) {
        char *argv[5];
        argv[0] = (char *)"grep";
        argv[1] = (char *)"-E";
        argv[2] = (char *)"^[[:space:]]*IgnorePkg";
        argv[3] = (char *)"/etc/pacman.conf";
        argv[4] = NULL;
        if (osr_run_capture(argv, &out)) held = word_match(str_text(&out), pkg);
    } else if (strcmp(mgr, "dnf") == 0) {
        Str re;
        char *argv[7];
        str_init(&re);
        str_addzz(&re, "^[[:space:]]*exclude=.*\\b", pkg, "\\b",
                  (const char *)NULL);
        argv[0] = (char *)"grep";
        argv[1] = (char *)"-rl";
        argv[2] = (char *)"-E";
        argv[3] = re.p;
        argv[4] = (char *)"/etc/dnf/dnf.conf";
        argv[5] = (char *)"/etc/yum.repos.d";
        argv[6] = NULL;
        if (osr_run_capture(argv, &out)) held = out.len > 0;
        str_free(&re);
    } else if (strcmp(mgr, "portage") == 0) {
        char *argv[5];
        argv[0] = (char *)"grep";
        argv[1] = (char *)"-rhw";
        argv[2] = (char *)pkg;
        argv[3] = (char *)"/etc/portage/package.mask";
        argv[4] = NULL;
        if (osr_run_capture(argv, &out)) held = uncommented(str_text(&out));
    } else if (strcmp(mgr, "xbps") == 0) {
        /* `ignorepkg=<name>` in the admin's /etc/xbps.d or the distribution's
         * /usr/share/xbps.d. On xbps a hold also fences xbps_clear_conflicts,
         * the one place os-rice REMOVES a package the user may have
         * installed (§2). */
        char *argv[6];
        argv[0] = (char *)"grep";
        argv[1] = (char *)"-rhE";
        argv[2] = (char *)"^[[:space:]]*ignorepkg=";
        argv[3] = (char *)"/etc/xbps.d";
        argv[4] = (char *)"/usr/share/xbps.d";
        argv[5] = NULL;
        if (osr_run_capture(argv, &out)) held = word_match(str_text(&out), pkg);
    }
    str_free(&out);
    return held;
}

/* APT_BOOTSTRAP_LISTS_DEFAULT -- the sources.list.d files os-rice writes
 * itself to bootstrap a vendor repo no Debian/Ubuntu archive carries (Yandex
 * Browser's and Chrome's, from lib/build_vendor.c). $OSR_APT_BOOTSTRAP_LISTS
 * overrides the list, so a test can point the check at a sandbox. */
#define APT_BOOTSTRAP_LISTS_DEFAULT                \
    "/etc/apt/sources.list.d/yandex-browser.list " \
    "/etc/apt/sources.list.d/google-chrome.list"

/* list_uri -- the first http(s) token on a `deb` line of an apt list file. */
static int list_uri(Str *out, const char *path) {
    char *buf;
    size_t len, pos = 0;
    Line line;
    int found = 0;

    buf = slurp(path, &len);
    if (buf == NULL) return 0;
    while (!found && next_line(buf, len, &pos, &line)) {
        const char *p = line.start;
        const char *end = line.start + line.len;
        size_t n;
        while (p < end && is_space(*p)) p++;
        if ((size_t)(end - p) < 3 || memcmp(p, "deb", 3) != 0) continue;
        if (p + 3 < end && !is_space(p[3])) continue; /* deb-src is not deb */
        p += 3;
        while (p < end && !found) {
            while (p < end && is_space(*p)) p++;
            n = 0;
            while (p + n < end && !is_space(p[n])) n++;
            if (n == 0) break;
            if ((n > 7 && memcmp(p, "http://", 7) == 0)
                || (n > 8 && memcmp(p, "https://", 8) == 0)) {
                str_add(out, p, n);
                found = 1;
            }
            p += n;
        }
    }
    free(buf);
    return found;
}

/* apt_uri_owners -- the apt list files mentioning uri, one per line into out:
 * those in beside's directory, and the sources.list next to that directory.
 * A substring match: the vendor adds a trailing slash, and a deb822 .sources
 * file puts the URI on a URIs: line. 0 when beside has no directory. */
static int apt_uri_owners(Str *out, const char *uri, const char *beside) {
    Str dir, parent;
    char *argv[6];
    const char *slash = strrchr(beside, '/');
    const char *up;

    if (slash == NULL) return 0;
    str_initv(&dir, &parent, (Str *)NULL);
    str_add(&dir, beside, (size_t)(slash - beside));
    up = strrchr(str_text(&dir), '/');
    str_add(&parent, str_text(&dir),
            up ? (size_t)(up - str_text(&dir)) : dir.len);
    str_addz(&parent, "/sources.list");

    argv[0] = (char *)"grep";
    argv[1] = (char *)"-rlF";
    argv[2] = (char *)uri;
    argv[3] = parent.p;
    argv[4] = dir.p;
    argv[5] = NULL;
    /* The exit status is ignored: after the deb822 migration
     * /etc/apt/sources.list is often absent, and grep exits 2 for it even
     * when the directory matched. The lines are what count. */
    (void)osr_run_capture(argv, out);
    str_freev(&parent, &dir, (Str *)NULL);
    return 1;
}

int osr_apt_repo_configured(const char *uri, const char *beside) {
    Str hits;
    size_t pos = 0;
    Line line;
    int found = 0;

    if (strcmp(osr_mod_pkg(), "apt") != 0) return 0;
    str_init(&hits);
    if (apt_uri_owners(&hits, uri, beside)) {
        while (!found && next_line(str_text(&hits), hits.len, &pos, &line))
            if (line.len > 0) found = 1;
    }
    str_free(&hits);
    return found;
}

/* prune_one -- delete our bootstrap list `ours` when another apt list already
 * describes its URI. */
static void prune_one(const char *ours) {
    Str uri, hits;
    size_t pos = 0;
    Line line;
    int other = 0;

    str_init(&uri);
    if (!list_uri(&uri, ours)) {
        str_free(&uri);
        return;
    }

    str_init(&hits);
    if (apt_uri_owners(&hits, str_text(&uri), ours)) {
        while (!other && next_line(str_text(&hits), hits.len, &pos, &line)) {
            if (line.len == 0) continue;
            if (line.len == strlen(ours)
                && memcmp(line.start, ours, line.len) == 0)
                continue;
            other = 1;
            osr_infof("dropping %s - %.*s already describes %s "
                      "(two signed-by values for one repo is fatal to apt 3.0)",
                      ours, (int)line.len, line.start, str_text(&uri));
        }
    }
    if (other) {
        char *rm[4];
        rm[0] = (char *)"rm";
        rm[1] = (char *)"-f";
        rm[2] = (char *)ours;
        rm[3] = NULL;
        osr_run_root(rm);
    }
    str_freev(&hits, &uri, (Str *)NULL);
}

void osr_apt_prune_bootstrap_lists(void) {
    const char *lists =
        env_str("OSR_APT_BOOTSTRAP_LISTS", APT_BOOTSTRAP_LISTS_DEFAULT);
    const char *p = lists;

    if (strcmp(osr_mod_pkg(), "apt") != 0) return;
    while (*p != '\0') {
        Str one;
        size_t n = 0;
        while (*p != '\0' && is_space(*p)) p++;
        while (p[n] != '\0' && !is_space(p[n])) n++;
        if (n == 0) break;
        str_init(&one);
        str_add(&one, p, n);
        if (file_exists(str_text(&one))) prune_one(str_text(&one));
        str_free(&one);
        p += n;
    }
}

/* refresh_fd -- an unlinked file every forked step shares: a byte in it means
 * the index was refreshed this run. A step runs in a child, so a flag it sets
 * in memory is gone with it. -1 outside a run, where `refreshed` will do. */
static int refresh_fd = -1;
static int refreshed = 0;

void osr_pkg_share_refresh(void) {
    refresh_fd = osr_scratch_fd("refresh", "", 0);
    if (refresh_fd >= 0) (void)fcntl(refresh_fd, F_SETFD, FD_CLOEXEC);
}

/* set_refreshed -- record that the index was refreshed this run. */
static void set_refreshed(void) {
    refreshed = 1;
    if (refresh_fd >= 0 && write(refresh_fd, "1", 1) != 1)
        osr_debugf("could not record the index refresh");
}

/* was_refreshed -- did this run refresh the index, in any of its steps? */
static int was_refreshed(void) {
    struct stat st;
    return refreshed
           || (refresh_fd >= 0 && fstat(refresh_fd, &st) == 0
               && st.st_size > 0);
}

/* UPGRADE_VAR -- "1" when the user agreed to a full pacman upgrade. */
#define UPGRADE_VAR "OSR_SYSTEM_UPGRADE"

void osr_pkg_ask_upgrade(void) {
    char answer[16];

    if (strcmp(osr_mod_pkg(), "pacman") != 0 || env_is_set(UPGRADE_VAR)
        || !isatty(0) || !isatty(1))
        return;
    osr_info(
        "Arch supports new packages only on an up-to-date system. Some "
        "upgrades need manual steps: read https://archlinux.org/news first");
    fputs("Run a full `pacman -Syu` before the first install? [y/N] ", stdout);
    fflush(stdout);
    if (fgets(answer, sizeof(answer), stdin) == NULL) answer[0] = '\0';
    osr_setenv(UPGRADE_VAR, *answer == 'y' || *answer == 'Y' ? "1" : "0");
}

int osr_pacman_has_list(const char *repo) {
    Str names;
    int have;

    str_init(&names);
    osr_list_dir(&names, env_str("OSR_PACMAN_SYNC", "/var/lib/pacman/sync"),
                 NULL, ".db");
    have = repo == NULL ? names.len > 0 : has_line(&names, repo);
    str_free(&names);
    return have;
}

/* refresh_pacman -- the whole system upgraded, when the user agreed to it.
 * Never new lists alone (`-Sy`) where there are some: a package from newer
 * lists on older libraries is a partial upgrade, which Arch does not support.
 * Without either, packages come from the lists of the last upgrade. */
static void refresh_pacman(void) {
    char *argv[4];
    int agreed = strcmp(env_str(UPGRADE_VAR, "0"), "1") == 0;

    if (!agreed && osr_pacman_has_list(NULL)) {
        osr_info("installing from the package lists of the last `pacman -Syu`");
        return;
    }
    argv[0] = (char *)"pacman";
    argv[1] = agreed ? (char *)"-Syu" : (char *)"-Sy";
    argv[2] = (char *)"--noconfirm";
    argv[3] = NULL;
    if (osr_run_root(argv) == 0) return;
    if (agreed)
        osr_die("pacman -Syu failed - finish the upgrade by hand, then run "
                "this again");
    osr_warn("package index refresh failed - continuing");
}

int osr_pkg_nonfree(const char *reason) {
    static const char *const repo[] = { "void-repo-nonfree", NULL };
    static int decided = 0; /* 0 unknown, 1 available, -1 refused */

    /* Only xbps has a repo to enable: Arch's nonfree is in the same repos,
     * Debian's non-free is a component that pkgmap rows resolve, and the rpm
     * distros' third-party repos are a bigger decision than one blob. */
    if (strcmp(osr_mod_pkg(), "xbps") != 0) return 1;
    if (decided != 0) return decided > 0;

    if (strcmp(env_str("OSR_NONFREE", "1"), "1") != 0) {
        osr_warnf("OSR_NONFREE=0 - not enabling void-repo-nonfree for %s",
                  reason != NULL ? reason : "a nonfree package");
        decided = -1;
        return 0;
    }
    if (osr_pkg_installed("void-repo-nonfree")) {
        decided = 1;
        return 1;
    }
    osr_warnf("%s is nonfree on Void - enabling void-repo-nonfree "
              "(decline with OSR_NONFREE=0)",
              reason != NULL ? reason : "the package");
    if (!osr_pkg_install_step("Enabling void-repo-nonfree", repo)) {
        osr_warn("could not enable void-repo-nonfree");
        decided = -1;
        return 0;
    }
    /* The index does not know about the repository that was just enabled. */
    osr_pkg_refresh();
    decided = 1;
    return 1;
}

void osr_pkg_refresh(void) {
    /* Over 40 lines: one refresh command per package manager. */
    const char *mgr;
    char *argv[8];

    if (osr_theme_only()) {
        (void)osr_theme_only_skip("pkg_refresh");
        return;
    }
    mgr = osr_mod_pkg();
    /* No once-per-run guard here: a module calls this after enabling a
     * repository, and a guard would make that a no-op. It satisfies
     * osr_pkg_refresh_once's guard instead. */
    set_refreshed();
    if (strcmp(mgr, "apt") == 0) {
        osr_apt_prune_bootstrap_lists();
        argv[0] = (char *)"env";
        argv[1] = (char *)"DEBIAN_FRONTEND=noninteractive";
        argv[2] = (char *)"apt-get";
        argv[3] = (char *)"update";
        argv[4] = (char *)"-q";
        argv[5] = (char *)"-o";
        argv[6] = (char *)"Dpkg::Use-Pty=0";
        argv[7] = NULL;
    } else if (strcmp(mgr, "termux") == 0) {
        /* `pkg upgrade`: apt update with Termux's mirror selection, then the
         * full upgrade. termux-main keeps one version of everything, so an
         * install against a stale tree fails to link (a yazi install hits
         *   CANNOT LINK EXECUTABLE "ffmpeg": cannot locate symbol ...
         * in ffmpeg's postinst). The first run on an old install downloads
         * every outdated package. No list pruning: Termux has no third-party
         * repos of ours. */
        argv[0] = (char *)"env";
        argv[1] = (char *)"DEBIAN_FRONTEND=noninteractive";
        argv[2] = (char *)"pkg";
        argv[3] = (char *)"upgrade";
        argv[4] = (char *)"-y";
        argv[5] = (char *)"-o";
        argv[6] = (char *)"Dpkg::Options::=--force-confold";
        argv[7] = NULL;
    } else if (strcmp(mgr, "dnf") == 0) {
        argv[0] = (char *)"dnf";
        argv[1] = (char *)"-q";
        argv[2] = (char *)"makecache";
        argv[3] = NULL;
    } else if (strcmp(mgr, "pacman") == 0) {
        refresh_pacman();
        return;
    } else if (strcmp(mgr, "apk") == 0) {
        argv[0] = (char *)"apk";
        argv[1] = (char *)"update";
        argv[2] = NULL;
    } else if (strcmp(mgr, "xbps") == 0) {
        argv[0] = (char *)"xbps-install";
        argv[1] = (char *)"-S";
        argv[2] = NULL;
    } else if (strcmp(mgr, "portage") == 0) {
        /* getuto provisions the keyring the official binhost verifies, and
         * emerge-webrsync's snapshot beats an rsync --sync. Both optional. */
        if (osr_have_cmd("getuto")) {
            char *g[2];
            g[0] = (char *)"getuto";
            g[1] = NULL;
            osr_run_root_quiet(g);
        }
        if (osr_have_cmd("emerge-webrsync")) {
            argv[0] = (char *)"emerge-webrsync";
            argv[1] = NULL;
        } else {
            argv[0] = (char *)"emerge";
            argv[1] = (char *)"--sync";
            argv[2] = (char *)"--quiet";
            argv[3] = NULL;
        }
    } else {
        return;
    }
    if (osr_run_root(argv) != 0)
        osr_warn("package index refresh failed - continuing");
}

void osr_pkg_refresh_once(void) {
    if (!was_refreshed()) osr_pkg_refresh();
}

/* --- the provider methods (§4) ------------------------------------------ */

/* field -- the n-th whitespace-separated field of a line, awk's $n. */
static void field(Str *out, const char *start, size_t len, int n) {
    const char *p = start, *end = start + len;
    int i;

    for (i = 1; i <= n; i++) {
        size_t w = 0;
        while (p < end && is_space(*p)) p++;
        while (p + w < end && !is_space(p[w])) w++;
        if (w == 0) return;
        if (i == n) {
            str_add(out, p, w);
            return;
        }
        p += w;
    }
}

/* via_script -- `script:[github:<owner/name> ]<url> [args...]`: the installer
 * downloaded, then run as `sh -s -- <args>` as the user (a plain whitespace
 * split, no quoting). The probe is the command it leaves behind, the logical
 * name; with a repository named, an older one than its newest release is
 * installed over. */
static int via_script(const char *name, const char *spec) {
    static const char github[] = "github:";
    Str words, repo, tag;
    const char *p = spec;
    char **argv;
    char *url_end;
    size_t argc;
    int ok = 1;

    str_initv(&words, &repo, &tag, (Str *)NULL);
    if (strncmp(p, github, sizeof(github) - 1) == 0) {
        p += sizeof(github) - 1;
        (void)next_word(&p, &repo);
        while (is_space(*p)) p++;
    }
    if (osr_have_cmd(name)) {
        if (repo.len == 0) osr_info_installed(name, NULL);
        if (repo.len == 0
            || !bld_release_check(&tag, str_text(&repo), name, name))
            goto done;
    }

    str_addz(&words, p);
    argv = (char **)calloc(8 + words.len, sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-s";
    argv[2] = (char *)"--";
    for (url_end = words.p; *url_end != '\0' && !is_space(*url_end);) url_end++;
    argc = osr_split_words(url_end, argv, 3); /* ends the URL with a NUL */
    argv[argc] = NULL;

    osr_infof("installing %s via script installer", name);
    ok = osr_fetch_pipe_user(words.p, argv);
    if (!ok) osr_warnf("script install failed for %s", name);
    free(argv);
done:
    str_freev(&words, &repo, &tag, (Str *)NULL);
    return ok;
}

/* user_test_x -- `test -x <path>` as OSR_USER. */
static int user_test_x(const char *path) {
    char *argv[4];
    argv[0] = (char *)"test";
    argv[1] = (char *)"-x";
    argv[2] = (char *)path;
    argv[3] = NULL;
    return osr_run_user(argv) == 0;
}

/* cargo_path -- ~/.cargo/bin/<leaf> in the riced user's home, into out. */
static void cargo_path(Str *out, const char *leaf) {
    str_setz(out, osr_mod_home(), "/.cargo/bin/", leaf, (const char *)NULL);
}

/* crate_version -- the installed version of crate, into out, "" when cargo did
 * not install it: `cargo install --list` heads each with `<crate> v1.2.3:`. */
static void crate_version(Str *out, const char *cargo, const char *crate) {
    Str list, head;
    char *argv[4];
    size_t pos = 0;
    Line line;

    str_reset(out);
    argv[0] = (char *)cargo;
    argv[1] = (char *)"install";
    argv[2] = (char *)"--list";
    argv[3] = NULL;
    str_initv(&list, &head, (Str *)NULL);
    (void)osr_run_user_capture(argv, &list);
    str_addzz(&head, crate, " v", (const char *)NULL);
    while (next_line(str_text(&list), list.len, &pos, &line)) {
        size_t n = head.len;
        if (line.len <= n || memcmp(line.start, str_text(&head), n) != 0)
            continue;
        while (n < line.len && line.start[n] != ':' && !is_space(line.start[n]))
            str_addc(out, line.start[n++]);
        break;
    }
    str_freev(&list, &head, (Str *)NULL);
}

/* cargo_install -- get the newest crate; 0 when both routes failed. Either
 * does nothing when the newest one is installed. binstall first, for a
 * prebuilt binary; not every crate and arch has one, so a failure falls
 * through to the source build. */
static int cargo_install(const char *cargo, const char *name,
                         const char *crate) {
    Str binstall;
    char *argv[5];
    int have;

    str_init(&binstall);
    cargo_path(&binstall, "cargo-binstall");
    have = user_test_x(str_text(&binstall));
    str_free(&binstall);

    argv[0] = (char *)cargo;
    argv[3] = (char *)crate;
    argv[4] = NULL;
    if (have) {
        argv[1] = (char *)"binstall";
        argv[2] = (char *)"--no-confirm";
        if (osr_run_user(argv) == 0) return 1;
        osr_warnf(
            "cargo-binstall failed for %s - falling back to a source build",
            name);
    }
    argv[1] = (char *)"install";
    argv[2] = (char *)"--locked";
    return osr_run_user(argv) == 0;
}

/* cargo_upgrade -- a crate already here brought to the newest version. A
 * failure warns: the old one still works. */
static void cargo_upgrade(const char *cargo, const char *name,
                          const char *crate) {
    Str have, now;

    str_initv(&have, &now, (Str *)NULL);
    crate_version(&have, cargo, crate);
    if (!cargo_install(cargo, name, crate)) {
        osr_warnf("upgrade failed: %s - keeping the installed version", name);
    } else {
        crate_version(&now, cargo, crate);
        if (strcmp(str_text(&have), str_text(&now)) == 0)
            osr_info_installed(name, str_text(&now));
        else
            osr_infof("upgraded %s %s -> %s", name, str_text(&have),
                      str_text(&now));
    }
    str_freev(&have, &now, (Str *)NULL);
}

int osr_pkg_cargo(const char *name, const char *crate) {
    Str bin, cargo;
    int have, usable;

    str_initv(&bin, &cargo, (Str *)NULL);
    cargo_path(&bin, name);
    cargo_path(&cargo, "cargo");
    have = user_test_x(str_text(&bin));
    usable = user_test_x(str_text(&cargo));
    /* Not every cargo is rustup's: Termux's is in $PREFIX/bin. */
    if (!usable && osr_have_cmd("cargo")) {
        str_setz(&cargo, "cargo", (const char *)NULL);
        usable = 1;
    }

    if (have && usable) {
        cargo_upgrade(str_text(&cargo), name, crate);
    } else if (have) {
        osr_info_installed(name, NULL);
    } else if (!usable) {
        osr_die(
            "cargo not found for %s - install 'rust' before any cargo: package",
            name);
    } else {
        osr_infof("installing %s via cargo (%s)", name, crate);
        if (!cargo_install(str_text(&cargo), name, crate))
            osr_die("cargo install failed for %s", name);
    }
    str_freev(&bin, &cargo, (Str *)NULL);
    return 1;
}

const char *osr_pkg_aur_helper(void) {
    if (osr_have_cmd("paru")) return "paru";
    if (osr_have_cmd("yay")) return "yay";
    return "";
}

/* report_aur -- an installed AUR package: say so, and when the AUR has a newer
 * one. Only said: like pacman's own, it is brought by a system upgrade. */
static void report_aur(const char *pkg) {
    const char *helper = osr_pkg_aur_helper();
    Str list, word;
    char *argv[3];
    size_t pos = 0;
    Line line;
    int newer = 0;

    str_initv(&list, &word, (Str *)NULL);
    argv[0] = (char *)helper;
    argv[1] = (char *)"-Qua";
    argv[2] = NULL;
    if (*helper != '\0') (void)osr_run_user_capture(argv, &list);
    while (!newer && next_line(str_text(&list), list.len, &pos, &line)) {
        field(&word, line.start, line.len, 1);
        newer = strcmp(str_text(&word), pkg) == 0;
    }
    if (newer)
        osr_infof("%.*s is available: `%s -Syu` brings it", (int)line.len,
                  line.start, helper);
    else
        osr_info_installed(pkg, NULL);
    str_freev(&list, &word, (Str *)NULL);
}

/* via_aur -- an AUR package through paru or yay, as the user. The probe is
 * `pacman -Q`: an AUR package registers like a native one, and its binary is
 * often named otherwise (visual-studio-code-insiders-bin -> code-insiders). */
static int via_aur(const char *name, const char *pkg) {
    const char *helper;
    char *argv[7];

    argv[0] = (char *)"pacman";
    argv[1] = (char *)"-Q";
    argv[2] = (char *)pkg;
    argv[3] = NULL;
    if (osr_run_quiet(argv) == 0) {
        report_aur(pkg);
        return 1;
    }
    helper = osr_pkg_aur_helper();
    if (*helper == '\0') {
        osr_warnf(
            "no AUR helper (paru/yay) for %s - install 'paru' before any aur: package",
            name);
        return 0;
    }
    osr_infof("installing %s via %s (AUR)", pkg, helper);
    argv[0] = (char *)helper;
    argv[1] = (char *)"-S";
    argv[2] = (char *)"--needed";
    argv[3] = (char *)"--noconfirm";
    argv[4] = (char *)pkg;
    argv[5] = NULL;
    if (osr_run_user(argv) != 0) {
        osr_warnf("AUR install failed for %s", pkg);
        return 0;
    }
    return 1;
}

/* via_source -- the builder fn the row names, behind a `command -v <pkg>`
 * probe (§2, §4). Dies for an unknown builder: a typo in a map would
 * otherwise install nothing and report success. */
static int via_source(const char *pkg, const char *fn) {
    if (osr_have_cmd(pkg) && !osr_build_upgrades(fn)) {
        osr_info_installed(pkg, NULL);
        return 1;
    }
    if (!osr_build_has(fn))
        osr_die("no such builder: %s (from the %s row in lib/pkgmap/)", fn,
                pkg);
    osr_infof("getting %s (%s)", pkg, fn);
    if (!osr_build_run(fn)) osr_die("%s failed for %s", fn, pkg);
    return 1;
}

/* has_sub -- is needle anywhere in these len bytes? */
static int has_sub(const char *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    size_t i;

    if (n > len) return 0;
    for (i = 0; i + n <= len; i++) {
        if (memcmp(hay + i, needle, n) == 0) return 1;
    }
    return 0;
}

/* revdep_count -- how many installed packages depend on name
 * (`xbps-query -X`). */
static long revdep_count(const char *name) {
    Str out;
    size_t pos = 0;
    Line line;
    long n = 0;
    char *q[4];

    q[0] = (char *)"xbps-query";
    q[1] = (char *)"-X";
    q[2] = (char *)name;
    q[3] = NULL;
    str_init(&out);
    osr_run_capture(q, &out);
    while (next_line(str_text(&out), out.len, &pos, &line))
        if (line.len > 0) n++;
    str_free(&out);
    return n;
}

/* clear_conflict -- one `CONFLICT: <new> with installed pkg <old> ...` line:
 * <old> is removed unless it is held or another package needs it. */
static void clear_conflict(const Line *line) {
    /* Over 40 lines: parse the line, then two fences before the removal. */
    Str new_pkg, old_pkg, name;
    char *q[4];
    long needed;

    str_initv(&new_pkg, &old_pkg, &name, (Str *)NULL);
    field(&new_pkg, line->start, line->len, 2);
    field(&old_pkg, line->start, line->len, 6);
    if (old_pkg.len > 0) {
        /* <name>-<version>_<rev> -> <name>; xbps-uhelper ships with xbps. */
        q[0] = (char *)"xbps-uhelper";
        q[1] = (char *)"getpkgname";
        q[2] = old_pkg.p;
        q[3] = NULL;
        if (!osr_run_capture(q, &name)) str_reset(&name);
        str_trim_trailing(&name, '\n');
    }

    if (name.len == 0) {
        /* nothing to act on */
    } else if (native_held(str_text(&name))) {
        osr_warnf("%s is held - leaving it, %s cannot install",
                  str_text(&old_pkg), str_text(&new_pkg));
    } else if ((needed = revdep_count(str_text(&name))) > 0) {
        osr_warnf(
            "%s conflicts with %s but %ld package(s) need it - leaving it",
            str_text(&old_pkg), str_text(&new_pkg), needed);
    } else {
        osr_warnf(
            "%s conflicts with %s (same program, different implementation) - replacing it",
            str_text(&old_pkg), str_text(&new_pkg));
        q[0] = (char *)"xbps-remove";
        q[1] = (char *)"-y";
        q[2] = name.p;
        q[3] = NULL;
        if (osr_run_root_quiet(q) != 0) {
            osr_warnf("could not remove %s - %s will fail to install",
                      str_text(&name), str_text(&new_pkg));
        }
    }
    str_freev(&name, &new_pkg, &old_pkg, (Str *)NULL);
}

/* xbps_clear_conflicts -- remove the installed packages that would abort the
 * xbps transaction for todo (space-separated), as a dry run (-n) names them:
 *
 *   CONFLICT: unclutter-xfixes-1.6_1 with installed pkg unclutter-8_5
 *     (matched by unclutter>=0)
 *
 * unclutter-xfixes provides `unclutter`, so the original blocks the WHOLE
 * batch. Only the `with installed pkg` form is acted on: "in transaction" is
 * two new packages disagreeing, with no basis to pick one. The one place
 * os-rice removes a package the user may have installed, which §2 otherwise
 * forbids, so clear_conflict leaves held and needed packages alone. */
static void xbps_clear_conflicts(const char *todo) {
    Str out, words;
    char **argv;
    size_t argc;
    size_t pos = 0;
    Line line;

    str_initv(&out, &words, (Str *)NULL);
    str_addz(&words, todo);
    argv = (char **)calloc(words.len + 4, sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argv[0] = (char *)"xbps-install";
    argv[1] = (char *)"-n";
    argc = osr_split_words(words.p, argv, 2);
    argv[argc] = NULL;
    /* A repo that will not sync is the real install's to report. */
    osr_run_root_capture(argv, &out);
    free(argv);

    while (next_line(str_text(&out), out.len, &pos, &line)) {
        if (line.len >= 9 && memcmp(line.start, "CONFLICT:", 9) == 0
            && has_sub(line.start, line.len, "with installed pkg"))
            clear_conflict(&line);
    }
    str_freev(&out, &words, (Str *)NULL);
}

/* probe_out -- `<fixed...> <pkg>`, a read: its stdout into out, emptied when
 * the command fails or is missing. */
static void probe_out(Str *out, const char *const fixed[], const char *pkg) {
    char *argv[10];
    size_t n = 0;

    while (fixed[n] != NULL && n < 8) {
        argv[n] = (char *)fixed[n];
        n++;
    }
    argv[n++] = (char *)pkg;
    argv[n] = NULL;
    str_reset(out);
    if (!osr_run_capture(argv, out)) str_reset(out);
}

/* key_value -- the first word after `key` (and any `:`) on the first line of
 * text holding it, appended to out: `Candidate:` in apt-cache policy. */
static void key_value(Str *out, const char *text, const char *key) {
    const char *p = strstr(text, key);

    if (p == NULL) return;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    while (*p != '\0' && !is_space(*p)) str_addc(out, *p++);
}

/* first_word -- the first word of text, with a leading `<pkg>-` (apk and
 * xbps print name-version) dropped, into out. */
static void first_word(Str *out, const Str *text, const char *pkg) {
    size_t n = strlen(pkg);
    Str w;

    str_init(&w);
    field(&w, str_text(text), text->len, 1);
    if (w.len > n && strncmp(str_text(&w), pkg, n) == 0 && w.p[n] == '-')
        str_addz(out, str_text(&w) + n + 1);
    else
        str_add(out, str_text(&w), w.len);
    str_free(&w);
}

/* native_versions -- the installed and the candidate version of a native
 * package, from the local index; each "" where the manager does not say. */
static void native_versions(const char *pkg, Str *have, Str *want) {
    /* Over 40 lines: one probe pair per package manager. */
    static const char *const apt[] = { "apt-cache", "policy", NULL };
    static const char *const pac_q[] = { "pacman", "-Q", NULL };
    static const char *const pac_si[] = { "pacman", "-Si", NULL };
    static const char *const rpm[] = { "rpm", "-q", "--qf",
                                       "%{VERSION}-%{RELEASE}\n", NULL };
    const char *dnf[9];
    static const char *const apk_i[] = { "apk", "list", "-I", NULL };
    static const char *const apk_a[] = { "apk", "list", NULL };
    static const char *const xq_i[] = { "xbps-query", "-p", "pkgver", NULL };
    static const char *const xq_r[] = { "xbps-query", "-R", "-p", "pkgver",
                                        NULL };
    const char *mgr = osr_mod_pkg();
    Str out, arch;

    str_reset(have);
    str_reset(want);
    str_initv(&out, &arch, (Str *)NULL);
    if (strcmp(mgr, "apt") == 0 || strcmp(mgr, "termux") == 0) {
        probe_out(&out, apt, pkg);
        key_value(have, str_text(&out), "Installed:");
        key_value(want, str_text(&out), "Candidate:");
    } else if (strcmp(mgr, "pacman") == 0) {
        probe_out(&out, pac_q, pkg);
        field(have, str_text(&out), out.len, 2);
        probe_out(&out, pac_si, pkg);
        key_value(want, str_text(&out), "\nVersion");
    } else if (strcmp(mgr, "dnf") == 0) {
        probe_out(&out, rpm, pkg);
        field(have, str_text(&out), out.len, 1);
        /* A vendor's repository lists every architecture at once, each at a
         * version of its own. */
        str_setz(&arch, "--arch=", env_str("OSR_ARCH", "x86_64"), ",noarch",
                 (const char *)NULL);
        dnf[0] = "dnf";
        dnf[1] = "-q";
        dnf[2] = "-C";
        dnf[3] = "repoquery";
        dnf[4] = "--latest-limit=1";
        dnf[5] = arch.p;
        dnf[6] = "--qf";
        dnf[7] = "%{version}-%{release}\n";
        dnf[8] = NULL;
        probe_out(&out, dnf, pkg);
        field(want, str_text(&out), out.len, 1);
    } else if (strcmp(mgr, "apk") == 0) {
        probe_out(&out, apk_i, pkg);
        first_word(have, &out, pkg);
        probe_out(&out, apk_a, pkg);
        first_word(want, &out, pkg);
    } else if (strcmp(mgr, "xbps") == 0) {
        probe_out(&out, xq_i, pkg);
        first_word(have, &out, pkg);
        probe_out(&out, xq_r, pkg);
        first_word(want, &out, pkg);
    }
    str_freev(&out, &arch, (Str *)NULL);
    if (strcmp(str_text(have), "(none)") == 0) str_reset(have);
    if (strcmp(str_text(want), "(none)") == 0) str_reset(want);
}

void osr_pkg_native_version(Str *out, const char *pkg) {
    Str newest;

    str_init(&newest);
    native_versions(pkg, out, &newest);
    str_free(&newest);
}

/* upgrades_alone -- can this manager upgrade one package without a partial
 * upgrade of the system? Rolling distros (pacman, xbps, portage) cannot, and
 * Termux's refresh already upgrades everything. */
static int upgrades_alone(const char *mgr) {
    return strcmp(mgr, "apt") == 0 || strcmp(mgr, "dnf") == 0
           || strcmp(mgr, "apk") == 0;
}

/* check_installed -- an installed package: up to date, or newer in the index.
 * A newer one is appended to `upgrades` where upgrading it alone is safe and
 * it is not held, and reported otherwise. */
static void check_installed(const char *pkg, Str *upgrades) {
    const char *mgr = osr_mod_pkg();
    Str have, want;

    str_init(&have);
    str_init(&want);
    native_versions(pkg, &have, &want);
    if (have.len == 0 || want.len == 0 || strcmp(have.p, want.p) == 0
        || osr_ver_cmp(want.p, have.p) < 0) {
        osr_info_installed(pkg, str_text(&have));
    } else if (!upgrades_alone(mgr) || native_held(pkg)) {
        osr_infof("%s %s installed, %s available: a system upgrade brings it",
                  pkg, have.p, want.p);
    } else {
        osr_infof("upgrading %s %s -> %s", pkg, have.p, want.p);
        if (upgrades->len > 0) str_addc(upgrades, ' ');
        str_addz(upgrades, pkg);
    }
    str_freev(&have, &want, (Str *)NULL);
}

/* announce -- `installing <pkg> <version>` for each word of todo, the version
 * from the freshly refreshed index where the manager says. */
static void announce(const char *todo) {
    Str w, have, want;
    const char *p = todo;

    str_initv(&w, &have, &want, (Str *)NULL);
    while (next_word(&p, &w)) {
        native_versions(str_text(&w), &have, &want);
        osr_infof("installing %s%s%s", str_text(&w), want.len > 0 ? " " : "",
                  str_text(&want));
    }
    str_freev(&w, &have, &want, (Str *)NULL);
}

/* native_upgrade -- upgrade these installed packages in one command, keeping
 * every config file the user changed. A failure warns: the old version is
 * still there and still works. */
static void native_upgrade(const char *list) {
    static const char *const apt[] = { "env",
                                       "DEBIAN_FRONTEND=noninteractive",
                                       "apt-get",
                                       "install",
                                       "--only-upgrade",
                                       "-y",
                                       "-q",
                                       "-o",
                                       "Dpkg::Use-Pty=0",
                                       "-o",
                                       "Dpkg::Options::=--force-confdef",
                                       "-o",
                                       "Dpkg::Options::=--force-confold",
                                       NULL };
    static const char *const dnf[] = { "dnf", "upgrade", "-y", NULL };
    static const char *const apk[] = { "apk", "add", "-u", NULL };
    const char *mgr = osr_mod_pkg();
    const char *const *head = strcmp(mgr, "apt") == 0   ? apt
                              : strcmp(mgr, "dnf") == 0 ? dnf
                                                        : apk;
    char **argv;
    size_t argc;
    Str words;

    str_init(&words);
    str_addz(&words, list);
    argv = (char **)calloc(16 + words.len, sizeof(char *));
    if (argv == NULL) osr_die_oom();
    for (argc = 0; head[argc] != NULL; argc++) argv[argc] = (char *)head[argc];
    argc = osr_split_words(words.p, argv, argc);
    argv[argc] = NULL;

    osr_pkg_refresh_once();
    if (osr_run_root(argv) != 0)
        osr_warnf("upgrade failed: %s - keeping the installed version", list);
    free(argv);
    str_free(&words);
}

/* collect_native -- sort the native packages of names, which are the package
 * manager's own unless mapped has them resolved first: an installed one is
 * checked for a newer version (check_installed adds it to upgrades), a held
 * one is skipped, and the rest are appended to todo, space-separated. */
static void collect_native(const char *const names[], int mapped, Str *todo,
                           Str *upgrades) {
    Str rhs, word;
    const char *p;
    size_t i;

    str_initv(&rhs, &word, (Str *)NULL);
    for (i = 0; names[i] != NULL; i++) {
        str_reset(&rhs);
        if (mapped)
            osr_pkgmap_resolve(&rhs, names[i]);
        else
            str_addz(&rhs, names[i]);
        p = str_text(&rhs);
        if (spec_method(p) != M_NATIVE) continue;
        while (next_word(&p, &word)) {
            if (osr_pkg_native_installed(str_text(&word))) {
                check_installed(str_text(&word), upgrades);
            } else if (native_held(str_text(&word))) {
                osr_warnf("%s is held/pinned - skipping", str_text(&word));
            } else {
                if (todo->len > 0) str_addc(todo, ' ');
                str_addz(todo, str_text(&word));
            }
        }
    }
    str_freev(&rhs, &word, (Str *)NULL);
}

/* install_head -- the words that start mgr's install command, stored in argv;
 * returns how many. Dies for a manager with no native installer. */
static size_t install_head(char **argv, const char *mgr) {
    /* Over 40 lines: one command per package manager. */
    size_t argc = 0;

    if (strcmp(mgr, "apt") == 0) {
        argv[argc++] = (char *)"env";
        argv[argc++] = (char *)"DEBIAN_FRONTEND=noninteractive";
        argv[argc++] = (char *)"apt-get";
        argv[argc++] = (char *)"install";
        argv[argc++] = (char *)"-y";
        /* -q and no dpkg pty: the step log is a file, and apt/dpkg's
         * in-place progress redraws only make the tail window churn. */
        argv[argc++] = (char *)"-q";
        argv[argc++] = (char *)"-o";
        argv[argc++] = (char *)"Dpkg::Use-Pty=0";
    } else if (strcmp(mgr, "termux") == 0) {
        argv[argc++] = (char *)"env";
        argv[argc++] = (char *)"DEBIAN_FRONTEND=noninteractive";
        argv[argc++] = (char *)"pkg";
        argv[argc++] = (char *)"install";
        argv[argc++] = (char *)"-y";
        argv[argc++] = (char *)"-o";
        argv[argc++] = (char *)"Dpkg::Use-Pty=0";
    } else if (strcmp(mgr, "dnf") == 0) {
        argv[argc++] = (char *)"dnf";
        argv[argc++] = (char *)"install";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "pacman") == 0) {
        argv[argc++] = (char *)"pacman";
        argv[argc++] = (char *)"-S";
        argv[argc++] = (char *)"--needed";
        argv[argc++] = (char *)"--noconfirm";
    } else if (strcmp(mgr, "apk") == 0) {
        argv[argc++] = (char *)"apk";
        argv[argc++] = (char *)"add";
    } else if (strcmp(mgr, "xbps") == 0) {
        argv[argc++] = (char *)"xbps-install";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "portage") == 0) {
        argv[argc++] = (char *)"emerge";
        argv[argc++] = (char *)"--quiet";
        argv[argc++] = (char *)"--noreplace";
        argv[argc++] = (char *)"--getbinpkg";
    } else {
        osr_die("no native installer for OSR_PKG='%s'", mgr);
    }
    return argc;
}

/* via_native -- pass 1: every native package of names in ONE install
 * command, and the installed ones with a newer version upgraded. Installed
 * and held packages drop out, so a rerun with nothing to do runs no package
 * manager at all (§2). Dies when the install fails. */
static int via_native(const char *const names[], int mapped) {
    Str todo, upgrades, desc;
    char **argv;
    size_t argc;
    const char *mgr = osr_mod_pkg();
    int rc;

    str_initv(&todo, &upgrades, &desc, (Str *)NULL);
    collect_native(names, mapped, &todo, &upgrades);
    if (upgrades.len > 0) native_upgrade(str_text(&upgrades));
    if (todo.len == 0) {
        str_freev(&todo, &upgrades, &desc, (Str *)NULL);
        return 1;
    }

    osr_pkg_refresh_once();
    announce(str_text(&todo));
    /* Cleared first, so one conflicting package cannot abort the batch. */
    if (strcmp(mgr, "xbps") == 0) xbps_clear_conflicts(str_text(&todo));

    str_addz(&desc, str_text(&todo)); /* todo is split in place below */
    argv = (char **)calloc(16 + todo.len, sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argc = install_head(argv, mgr);
    argc = osr_split_words(todo.p, argv, argc);
    argv[argc] = NULL;

    rc = osr_run_root(argv);
    /* Fatal: a module that goes on to configure a program the package manager
     * did not install leaves a box in a state nobody asked for. */
    if (rc != 0)
        osr_die("native install failed: %s (exit %d)%s", str_text(&desc), rc,
                strcmp(mgr, "pacman") == 0
                    ? " - if the lists are out of date, run `pacman -Syu`"
                    : "");
    free(argv);
    str_freev(&todo, &upgrades, &desc, (Str *)NULL);
    return 1;
}

int osr_pkg_native_install(const char *pkg) {
    const char *names[2];

    names[0] = pkg;
    names[1] = NULL;
    return via_native(names, 0);
}

int osr_pkg_install(const char *const names[]) {
    size_t i;

    if (osr_theme_only()) return osr_theme_only_skip("pkg_install");

    if (!via_native(names, 1)) return 0;
    /* Pass 2 in manifest order: the only dependency graph there is (§4). */
    for (i = 0; names[i] != NULL; i++) {
        Str rhs;
        int ok = 1;
        str_init(&rhs);
        osr_pkgmap_resolve(&rhs, names[i]);
        switch (spec_method(str_text(&rhs))) {
        case M_NATIVE: /* pass 1 had it */ break;
        case M_SCRIPT:
            ok = via_script(names[i], spec_arg(str_text(&rhs)));
            break;
        case M_CARGO:
            ok = osr_pkg_cargo(names[i], spec_arg(str_text(&rhs)));
            break;
        case M_AUR: ok = via_aur(names[i], spec_arg(str_text(&rhs))); break;
        case M_SOURCE:
            ok = via_source(names[i], spec_arg(str_text(&rhs)));
            break;
        default:
            osr_warnf(
                "provider '%.*s:' not yet implemented (%s) - covers native/script/source/cargo/aur",
                (int)(strchr(str_text(&rhs), ':') - str_text(&rhs)),
                str_text(&rhs), names[i]);
            ok = 0;
            break;
        }
        str_free(&rhs);
        if (!ok) return 0;
    }
    return 1;
}

int osr_pkg_need(const char *name, const char *test_command) {
    const char *names[2];
    const char *probe =
        (test_command != NULL && *test_command != '\0') ? test_command : name;

    if (osr_have_cmd(probe)) return 1;
    names[0] = name;
    names[1] = NULL;
    if (!osr_pkg_install(names)) return 0;
    return osr_have_cmd(probe);
}

/* --- the command surface: `osr pkg <verb>` ----------------------------- */

/* pkg_usage -- the subcommands on stderr; exit status 2. */
static int pkg_usage(void) {
    fputs("usage: osr pkg <subcommand> [args]\n\n", stderr);
    fputs(
        "  install <names...>  resolve, batch the native ones, dispatch providers\n",
        stderr);
    fputs(
        "  remove <names...>   remove the native ones that are actually there\n",
        stderr);
    fputs(
        "  installed <name>    exit 0 when it is installed under its method\n",
        stderr);
    fputs("  map <name>          what lib/pkgmap resolves that name to\n",
          stderr);
    return 2;
}

/* collect_installed -- the installed native packages of names, appended to
 * rm space-separated; a non-native row is warned about and skipped. Absent
 * packages drop out: every native remover fails on an unknown one, which
 * would make a module that removes a stack it replaces fatal on a first run
 * (§2). */
static void collect_installed(const char *const names[], Str *rm) {
    Str rhs, word;
    const char *p;
    size_t i;

    str_initv(&rhs, &word, (Str *)NULL);
    for (i = 0; names[i] != NULL; i++) {
        str_reset(&rhs);
        osr_pkgmap_resolve(&rhs, names[i]);
        p = str_text(&rhs);
        if (spec_method(p) != M_NATIVE) {
            osr_warnf("pkg_remove skips non-native %s (%s)", names[i], p);
            continue;
        }
        while (next_word(&p, &word)) {
            if (osr_pkg_native_installed(str_text(&word))) {
                if (rm->len > 0) str_addc(rm, ' ');
                str_addz(rm, str_text(&word));
            } else {
                osr_infof("%s not installed - nothing to remove",
                          str_text(&word));
            }
        }
    }
    str_freev(&rhs, &word, (Str *)NULL);
}

/* remove_head -- the words that start mgr's remove command, stored in argv;
 * returns how many, 0 for an unknown manager. */
static size_t remove_head(char **argv, const char *mgr) {
    size_t argc = 0;

    if (strcmp(mgr, "apt") == 0) {
        argv[argc++] = (char *)"apt-get";
        argv[argc++] = (char *)"remove";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "termux") == 0) {
        argv[argc++] = (char *)"pkg";
        argv[argc++] = (char *)"uninstall";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "dnf") == 0) {
        argv[argc++] = (char *)"dnf";
        argv[argc++] = (char *)"remove";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "pacman") == 0) {
        argv[argc++] = (char *)"pacman";
        argv[argc++] = (char *)"-R";
        argv[argc++] = (char *)"--noconfirm";
    } else if (strcmp(mgr, "apk") == 0) {
        argv[argc++] = (char *)"apk";
        argv[argc++] = (char *)"del";
    } else if (strcmp(mgr, "xbps") == 0) {
        argv[argc++] = (char *)"xbps-remove";
        argv[argc++] = (char *)"-y";
    } else if (strcmp(mgr, "portage") == 0) {
        argv[argc++] = (char *)"emerge";
        argv[argc++] = (char *)"--deselect";
        argv[argc++] = (char *)"--quiet";
    }
    return argc;
}

int osr_pkg_remove(const char *const names[]) {
    Str rm;
    const char *mgr = osr_mod_pkg();
    char **argv;
    size_t argc;
    int rc = 0;

    if (osr_theme_only()) return osr_theme_only_skip("pkg_remove");

    str_init(&rm);
    collect_installed(names, &rm);
    if (rm.len == 0) {
        str_free(&rm);
        return 1;
    }

    argv = (char **)calloc(8 + rm.len, sizeof(char *));
    if (argv == NULL) osr_die_oom();
    argc = remove_head(argv, mgr);
    if (argc > 0) {
        argc = osr_split_words(rm.p, argv, argc);
        argv[argc] = NULL;
        rc = osr_run_root(argv);
    }
    free(argv);
    str_free(&rm);
    /* portage's deselect only drops the world entry; the packages themselves
     * go with the depclean that follows it. */
    if (rc == 0 && strcmp(mgr, "portage") == 0) {
        char *dc[4];
        dc[0] = (char *)"emerge";
        dc[1] = (char *)"--depclean";
        dc[2] = (char *)"--quiet";
        dc[3] = NULL;
        rc = osr_run_root(dc);
    }
    return rc == 0;
}

int osr_pkg_main(int argc, char **argv) {
    if (argc < 2) return pkg_usage();

    if (strcmp(argv[1], "map") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_pkgmap_resolve(&out, argv[2]);
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "installed") == 0 && argc == 3) {
        return osr_pkg_installed(argv[2]) ? 0 : 1;
    }
    if (strcmp(argv[1], "remove") == 0 && argc >= 3) {
        return osr_pkg_remove((const char *const *)(argv + 2)) ? 0 : 1;
    }
    if (strcmp(argv[1], "install") == 0 && argc >= 3) {
        /* argv is already NULL-terminated by the C runtime, so the tail of the
         * vector IS the NULL-terminated name list osr_pkg_install wants. */
        return osr_pkg_install((const char *const *)(argv + 2)) ? 0 : 1;
    }
    return pkg_usage();
}

#else /* _WIN32 */

/* --- the Windows dispatch --------------------------------------------------
 *
 * ONE PROVIDER PER ROW, AND IT IS USED: a trust boundary. scoop, choco and
 * winget are separate namespaces, and the manager a project does NOT ship to
 * is where its name is free for anyone to claim, so falling through to the
 * next manager would install another publisher's software, silently. A row
 * naming two providers is a map error.
 *
 * A MISSING MANAGER IS INSTALLED, NOT ROUTED AROUND: scoop per-user from
 * get.scoop.sh, choco from community.chocolatey.org, winget from
 * asheroto/winget-install. The last two need Administrator, so the run
 * elevates once, up front, as lib/install.c warms sudo.
 * ------------------------------------------------------------------------- */

/* expand_env -- in with its %NAME%s replaced, into out; 0 when it does not
 * fit. The registry holds TEMP, ComSpec and Path unexpanded, and nothing that
 * reads them from the environment expands them. */
static int expand_env(const char *in, char *out, unsigned long out_sz) {
    DWORD n = ExpandEnvironmentStringsA(in, out, (DWORD)out_sz);
    return n != 0 && n <= out_sz;
}

/* refresh_one_scope -- copy the string values under an Environment key
 * (HKLM's Machine or HKCU's User scope) into this process's environment: a
 * manager that just installed something wrote only the registry. Path is
 * skipped; refresh_path joins Machine;User. So is USERNAME: the Machine one is
 * SYSTEM, and sign-in replaces it. */
static void refresh_one_scope(HKEY root, const char *subkey) {
    HKEY key;
    DWORD index;
    char name[256];
    char value[4096];
    char expanded[8192];

    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return;

    index = 0;
    for (;;) {
        DWORD name_len = (DWORD)sizeof(name);
        DWORD value_len = (DWORD)sizeof(value);
        DWORD type;
        LONG rc = RegEnumValueA(key, index, name, &name_len, NULL, &type,
                                (BYTE *)value, &value_len);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) break;

        /* RegEnumValueA does not terminate a REG_SZ stored without a NUL. */
        if (value_len >= sizeof(value)) value_len = sizeof(value) - 1;
        value[value_len] = '\0';

        if ((type == REG_SZ || type == REG_EXPAND_SZ)
            && _stricmp(name, "Path") != 0 && _stricmp(name, "USERNAME") != 0) {
            const char *v = value;
            if (type == REG_EXPAND_SZ
                && expand_env(value, expanded, sizeof(expanded)))
                v = expanded;
            SetEnvironmentVariableA(name, v);
        }
        index++;
    }

    RegCloseKey(key);
}

int osr_reg_read_str(void *root, const char *subkey, const char *value,
                     char *out, unsigned long out_sz) {
    HKEY key;
    DWORD len;
    LONG rc;

    out[0] = '\0';
    if (RegOpenKeyExA((HKEY)root, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return 0;

    len = (DWORD)out_sz - 1;
    rc = RegQueryValueExA(key, value, NULL, NULL, (BYTE *)out, &len);
    RegCloseKey(key);

    if (rc != ERROR_SUCCESS) {
        out[0] = '\0';
        return 0;
    }
    if (len >= out_sz) len = (DWORD)out_sz - 1;
    out[len] = '\0';
    return out[0] != '\0';
}

/* refresh_path -- Path as a new shell would see it: Machine, then User. */
static void refresh_path(void) {
    char machine[4096];
    char user[4096];
    char joined[8194];
    char expanded[16384];

    osr_reg_read_str(
        HKEY_LOCAL_MACHINE,
        "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",
        "Path", machine, sizeof(machine));
    osr_reg_read_str(HKEY_CURRENT_USER, "Environment", "Path", user,
                     sizeof(user));

    sprintf(joined, "%s;%s", machine, user);
    SetEnvironmentVariableA(
        "Path",
        expand_env(joined, expanded, sizeof(expanded)) ? expanded : joined);
}

int osr_pkg_nonfree(const char *reason) {
    (void)reason; /* no nonfree repository to enable */
    return 1;
}

void osr_pkg_refresh(void) {
    /* No shared index to refresh: each manager keeps its own. What an install
     * leaves stale is this process's environment. */
    refresh_one_scope(
        HKEY_LOCAL_MACHINE,
        "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment");
    refresh_one_scope(HKEY_CURRENT_USER, "Environment");
    refresh_path();
}

/* --- the managers --------------------------------------------------------- */

/* mgr_exe -- the command a method's manager is invoked as, which is also the
 * name it is looked for on PATH under. NULL for a method that is not one of
 * the three. */
static const char *mgr_exe(Method m) {
    switch (m) {
    case M_SCOOP: return "scoop";
    case M_CHOCO: return "choco";
    case M_WINGET: return "winget";
    default: return NULL;
    }
}

/* mgr_bootstrap_needs_admin -- does installing this manager need
 * Administrator? All but scoop (per-user): choco writes C:\ProgramData, and
 * winget's prerequisites are machine-wide. Using a present winget does not. */
static int mgr_bootstrap_needs_admin(Method m) { return m != M_SCOOP; }

/* bootstrap_scoop -- scoop's documented installer, per-user under
 * %USERPROFILE%\scoop. An elevated run must pass -RunAsAdmin, through a
 * script block so no quotes nest inside the quoted -Command. */
static void bootstrap_scoop(void) {
    if (osr_is_admin()) {
        osr_run_step_cmd(
            "installing scoop (elevated)",
            "powershell -NoProfile -ExecutionPolicy Bypass -Command "
            "\"& ([scriptblock]::Create((irm get.scoop.sh))) -RunAsAdmin\"");
    } else {
        osr_run_step_cmd(
            "installing scoop (no admin required)",
            "powershell -NoProfile -ExecutionPolicy Bypass -Command "
            "\"irm get.scoop.sh | iex\"");
    }
}

/* bootstrap_choco -- the one-liner from chocolatey.org/install, with the TLS
 * 1.2 opt-in (3072) .NET's WebClient needs for community.chocolatey.org. 0
 * when not elevated, after printing the command to run by hand. */
static int bootstrap_choco(void) {
    if (!osr_is_admin()) {
        osr_warnf(
            "choco is not installed, and its installer requires Administrator rights.");
        osr_warnf("  or run this yourself in an Administrator PowerShell:");
        osr_warnf(
            "  Set-ExecutionPolicy Bypass -Scope Process -Force; iex ((New-Object "
            "System.Net.WebClient).DownloadString('https://community.chocolatey.org/install.ps1'))");
        osr_warnf("  https://chocolatey.org/install");
        return 0;
    }
    osr_run_step_cmd(
        "installing chocolatey",
        "powershell -NoProfile -ExecutionPolicy Bypass -Command "
        "\"[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor 3072; "
        "iex ((New-Object System.Net.WebClient).DownloadString('https://community.chocolatey.org/install.ps1'))\"");
    return 1;
}

/* bootstrap_winget -- winget (App Installer) for an image that never got it.
 * Microsoft's route is the Store, so this runs asheroto/winget-install, from
 * its release asset rather than a URL shortener, so the command says what it
 * runs. Needs Administrator and Windows 10 1809+. 0 when not elevated. */
static int bootstrap_winget(void) {
    if (!osr_is_admin()) {
        osr_warnf(
            "winget is not installed, and installing it requires Administrator rights.");
        osr_warnf("  or run this yourself in an Administrator PowerShell:");
        osr_warnf(
            "  irm https://github.com/asheroto/winget-install/releases/latest/download/"
            "winget-install.ps1 | iex");
        osr_warnf("  https://github.com/asheroto/winget-install");
        return 0;
    }
    osr_run_step_cmd(
        "installing winget (App Installer + prerequisites)",
        "powershell -NoProfile -ExecutionPolicy Bypass -Command "
        "\"irm https://github.com/asheroto/winget-install/releases/latest/download/"
        "winget-install.ps1 | iex\"");
    return 1;
}

/* ensure_manager -- 1 when the manager m names is usable, installed from its
 * vendor's installer first if missing; never substituted. */
static int ensure_manager(Method m) {
    const char *exe = mgr_exe(m);
    char reason[200];

    if (exe == NULL) return 0;
    if (osr_have_cmd(exe)) return 1;
    /* The terminal may be older than the manager. */
    osr_pkg_refresh();
    if (osr_have_cmd(exe)) return 1;

    if (mgr_bootstrap_needs_admin(m) && !osr_is_admin()) {
        sprintf(
            reason,
            "%s is not installed, and installing it needs Administrator rights.",
            exe);
        /* A declined prompt is not fatal here: the bootstrap_* below prints
         * the command to run by hand, and the caller reports the failure. */
        (void)osr_elevate_now(reason);
    }

    switch (m) {
    case M_SCOOP: bootstrap_scoop(); break;
    case M_CHOCO:
        if (!bootstrap_choco()) return 0;
        break;
    case M_WINGET:
        if (!bootstrap_winget()) return 0;
        break;
    default: return 0;
    }

    osr_pkg_refresh();
    if (osr_have_cmd(exe)) return 1;

    osr_warnf(
        "%s is still not on PATH after installing it -- a new shell may be needed",
        exe);
    return 0;
}

/* ensure_bucket -- `scoop bucket add <b>`, whose non-zero exit for a present
 * bucket is ignored: a failed add shows as the install not finding the
 * manifest, the message worth showing. */
static void ensure_bucket(const char *bucket) {
    char cmd[300];
    char desc[200];
    sprintf(cmd, "scoop bucket add %s || exit /b 0", bucket);
    sprintf(desc, "scoop bucket %s", bucket);
    osr_run_step_cmd(desc, cmd);
}

/* split_scoop_id -- `extras/wezterm` into its bucket and name; a bare id has
 * an empty bucket (scoop's default, `main`). */
static void split_scoop_id(const char *id, char *bucket,
                           unsigned long bucket_sz, char *name,
                           unsigned long name_sz) {
    const char *slash = strchr(id, '/');

    bucket[0] = '\0';
    if (slash == NULL) {
        osr_copy_bounded(name, name_sz, id);
        return;
    }
    if ((unsigned long)(slash - id) < bucket_sz) {
        memcpy(bucket, id, (size_t)(slash - id));
        bucket[slash - id] = '\0';
    }
    osr_copy_bounded(name, name_sz, slash + 1);
}

/* --- the module-facing verbs ---------------------------------------------- */

int osr_pkg_native_installed(const char *pkg) {
    /* No one native database to ask: whether the command resolves is what
     * every caller wants to know. */
    return osr_have_cmd(pkg);
}

/* via_manager -- arg through scoop, choco or winget, installing the manager
 * first when it is missing; tc is the command the install should leave. */
static int via_manager(Method m, const char *name, const char *arg,
                       const char *tc) {
    /* Over 40 lines: ensure the manager, then one command per manager. */
    Str cmd, desc;
    int ok = 0;

    if (!ensure_manager(m)) {
        osr_warnf(
            "  %-14s skipped: the map provides it through %s, which is not "
            "installed and could not be installed",
            name, mgr_exe(m));
        return 0;
    }
    str_initv(&cmd, &desc, (Str *)NULL);
    if (m == M_SCOOP) {
        char bucket[96];
        char id[256];
        split_scoop_id(arg, bucket, sizeof(bucket), id, sizeof(id));
        if (bucket[0] != '\0') ensure_bucket(bucket);
        str_setz(&cmd, "scoop install ", id, (const char *)NULL);
    } else if (m == M_CHOCO) {
        str_setz(&cmd, "choco install ", arg, " -y", (const char *)NULL);
    } else {
        /* -e and --source winget: without them winget takes a substring
         * match from any source, the ambiguity this map exists to close. */
        /* An app that is off PATH (a browser) comes here on every run: the
         * install upgrades it, and fails when it is the newest already. What
         * settles it then is whether winget lists it. */
        str_setz(&cmd, "winget install --id ", arg,
                 " -e --source winget --accept-source-agreements"
                 " --accept-package-agreements || winget list --id ",
                 arg, " -e --source winget --accept-source-agreements",
                 (const char *)NULL);
    }
    str_setz(&desc, name, " via ", mgr_exe(m), " (", arg, ")",
             (const char *)NULL);
    if (osr_run_step_cmd(str_text(&desc), str_text(&cmd)) == 0) {
        osr_pkg_refresh();
        ok = 1;
        /* MSIX packages write PATH only for new sessions: still a success. */
        if (!osr_have_cmd(tc)) {
            osr_infof("%s installed. '%s' is not on PATH: open a new shell, or "
                      "start it from the Start menu",
                      name, tc);
        }
    }
    str_freev(&cmd, &desc, (Str *)NULL);
    return ok;
}

/* install_one -- one logical name through the one provider its row names;
 * test_command (NULL: the name) is the idempotency probe (§2). */
static int install_one(const char *name, const char *test_command) {
    /* Over 40 lines: one case per provider. */
    Str rhs;
    Method m;
    const char *arg;
    const char *tc =
        (test_command != NULL && *test_command != '\0') ? test_command : name;
    int ok = 0;

    if (osr_have_cmd(tc)) return 1;

    str_init(&rhs);
    osr_pkgmap_resolve(&rhs, name);
    m = spec_method(str_text(&rhs));
    arg = spec_arg(str_text(&rhs));

    switch (m) {
    case M_NATIVE:
        /* An unlisted name resolves to itself, and every route here is a
         * row: no row is a gap in the map. */
        osr_warnf(
            "no lib/pkgmap/windows.map row for '%s' (this machine: %s / %s / %s)",
            name, env_str("OSR_CODENAME", "?"), env_str("OSR_VERSION_ID", "?"),
            env_str("OSR_ARCH", "?"));
        break;

    case M_SOURCE:
        if (!osr_build_has(arg)) {
            osr_warnf("builder '%s' is not defined for %s -- add it to "
                      "a lib/build_*.c table",
                      arg, name);
            break;
        }
        osr_infof("getting %s (%s)", name, arg);
        ok = osr_build_run(arg);
        if (!ok) osr_warnf("%s failed for %s", arg, name);
        break;

    case M_SCRIPT:
        /* Per-user: a script that needs Administrator belongs behind a
         * source: builder that can declare so. */
        ok = osr_run_install_script(arg, name);
        if (ok && !osr_have_cmd(tc)) {
            osr_warnf(
                "%s: the install script finished but '%s' is not on PATH yet -- "
                "open a new shell",
                name, tc);
        }
        break;

    case M_SCOOP:
    case M_CHOCO:
    case M_WINGET: ok = via_manager(m, name, arg, tc); break;

    default:
        osr_warnf(
            "lib/pkgmap/windows.map row for '%s' names a method this build does "
            "not know (%s) -- a row names one of scoop:, choco:, winget:, "
            "source: or script:",
            name, str_text(&rhs));
        break;
    }

    str_free(&rhs);
    return ok;
}

int osr_pkg_need(const char *name, const char *test_command) {
    if (osr_theme_only()) return osr_theme_only_skip("pkg_install");
    return install_one(name, test_command);
}

int osr_pkg_install(const char *const names[]) {
    size_t i;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("pkg_install");

    /* No batch: there is no single manager to hand a list to. One name, one
     * row, one provider, in manifest order: the dependency graph (§4). */
    for (i = 0; names[i] != NULL; i++) {
        if (!install_one(names[i], NULL)) ok = 0;
    }
    return ok;
}

int osr_pkg_installed(const char *name) {
    /* Every method ends in a program on PATH (a manager's shim, a builder's
     * binary, a script's install), so that is the one probe. */
    return osr_have_cmd(name);
}

int osr_pkg_remove(const char *const names[]) {
    /* Over 40 lines: resolve, skip, then one command per manager. */
    Str cmd, desc;
    size_t i;
    int ok = 1;

    if (osr_theme_only()) return osr_theme_only_skip("pkg_remove");

    str_initv(&cmd, &desc, (Str *)NULL);
    for (i = 0; names[i] != NULL; i++) {
        Str rhs;
        Method m;
        const char *arg;

        str_init(&rhs);
        osr_pkgmap_resolve(&rhs, names[i]);
        m = spec_method(str_text(&rhs));
        arg = spec_arg(str_text(&rhs));

        /* Only a manager can remove what it installed: a builder's output is
         * only ever overwritten in place. */
        if (mgr_exe(m) == NULL) {
            osr_warnf(
                "pkg_remove skips %s (%s): only a manager can remove what it "
                "installed",
                names[i], str_text(&rhs));
            str_free(&rhs);
            continue;
        }
        if (!osr_have_cmd(mgr_exe(m))) {
            osr_infof("%s not installed - nothing to remove", names[i]);
            str_free(&rhs);
            continue;
        }

        if (m == M_SCOOP) {
            char bucket[96];
            char id[256];
            split_scoop_id(arg, bucket, sizeof(bucket), id, sizeof(id));
            str_setz(&cmd, "scoop uninstall ", id, (const char *)NULL);
        } else if (m == M_CHOCO) {
            str_setz(&cmd, "choco uninstall ", arg, " -y", (const char *)NULL);
        } else {
            str_setz(&cmd, "winget uninstall --id ", arg,
                     " -e --accept-source-agreements", (const char *)NULL);
        }
        str_setz(&desc, "removing ", names[i], " via ", mgr_exe(m),
                 (const char *)NULL);
        if (osr_run_step_cmd(str_text(&desc), str_text(&cmd)) != 0) ok = 0;
        str_free(&rhs);
    }
    str_freev(&cmd, &desc, (Str *)NULL);
    return ok;
}

int osr_pkg_cargo(const char *name, const char *crate) {
    Str cmd;
    int rc;

    if (osr_theme_only()) return osr_theme_only_skip("pkg_cargo");
    if (osr_have_cmd(name)) return 1;
    if (!osr_have_cmd("cargo")) {
        osr_warnf(
            "%s needs the Rust toolchain (cargo) -- install `rustup` first",
            name);
        return 0;
    }
    str_init(&cmd);
    str_setz(&cmd, "cargo install ", crate, " --locked", (const char *)NULL);
    rc = osr_run_step_cmd(name, str_text(&cmd));
    str_free(&cmd);
    return rc == 0;
}

/* No AUR and no apt lists here; defined so a module reads the same on both
 * systems. */
const char *osr_pkg_aur_helper(void) { return ""; }
void osr_apt_prune_bootstrap_lists(void) {}
int osr_apt_repo_configured(const char *uri, const char *beside) {
    (void)uri;
    (void)beside;
    return 0;
}

int osr_pkg_needs_admin(char **names, int count) {
    int i;

    /* A source: builder declares its own need in its group's table: only
     * it knows whether its recipe ends in a system-wide installer. script:
     * rows are per-user by definition (lib/pkgmap/windows.map). */
    for (i = 0; i < count; i++) {
        Str rhs;
        Method m;
        const char *arg;
        int needs = 0;

        str_init(&rhs);
        osr_pkgmap_resolve(&rhs, names[i]);
        m = spec_method(str_text(&rhs));
        arg = spec_arg(str_text(&rhs));

        if (m == M_SOURCE) {
            needs = osr_build_needs_admin(arg);
        } else if (mgr_exe(m) != NULL) {
            needs = !osr_have_cmd(mgr_exe(m)) && mgr_bootstrap_needs_admin(m);
        }
        str_free(&rhs);
        if (needs) return 1;
    }
    return 0;
}

/* --- the command surface: `osr pkg <verb>` ----------------------------- */

/* pkg_usage -- the subcommands on stderr; exit status 2. */
static int pkg_usage(void) {
    fputs("usage: osr pkg <subcommand> [args]\n\n", stderr);
    fputs(
        "  install <names...>  resolve each name and run the provider its row names\n",
        stderr);
    fputs(
        "  remove <names...>   ask the manager that installed it to remove it\n",
        stderr);
    fputs("  installed <name>    exit 0 when its command resolves\n", stderr);
    fputs("  map <name>          what lib/pkgmap resolves that name to\n",
          stderr);
    fputs("  refresh             re-read the environment from the registry\n",
          stderr);
    return 2;
}

int osr_pkg_main(int argc, char **argv) {
    if (argc < 2) return pkg_usage();

    if (strcmp(argv[1], "map") == 0 && argc == 3) {
        Str out;
        str_init(&out);
        osr_pkgmap_resolve(&out, argv[2]);
        str_addc(&out, '\n');
        out_flush(&out);
        str_free(&out);
        return 0;
    }
    if (strcmp(argv[1], "installed") == 0 && argc == 3) {
        return osr_pkg_installed(argv[2]) ? 0 : 1;
    }
    if (strcmp(argv[1], "refresh") == 0 && argc == 2) {
        osr_pkg_refresh();
        return 0;
    }
    /* argv[argc] is NULL, so the tail is the name list the verbs take. */
    if (strcmp(argv[1], "install") == 0 && argc > 2)
        return osr_pkg_install((const char *const *)(argv + 2)) ? 0 : 1;
    if (strcmp(argv[1], "remove") == 0 && argc > 2)
        return osr_pkg_remove((const char *const *)(argv + 2)) ? 0 : 1;
    return pkg_usage();
}

#endif /* _WIN32 */
