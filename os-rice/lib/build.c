/* lib/build.c -- the `source:` provider registry, and the artifact helpers.
 *
 * A builder is named by a pkgmap row (`lsd@jammy = source:provide_lsd_deb`),
 * which lib/pkg.c looks up through osr_build_has and osr_build_run here. A
 * function rather than a URL: a builder resolves a version, picks an asset
 * per architecture, installs its own build dependencies through the same map
 * and compiles, while the map row stays logic-free.
 *
 * The builders live in groups, one file and one table each (lib/buildkit.h):
 * lib/build_apps.c on both systems; lib/build_release.c, build_vendor.c,
 * build_opt.c and build_source.c on POSIX, written against lib/buildkit.c;
 * lib/build_win.c on Windows. This file searches their tables, and holds the
 * version and URL helpers both systems' builders share.
 *
 * Idempotency belongs to the caller: lib/pkg.c probes whether the program is
 * there and enters a builder only when there is work to do, unless the
 * registry marks it as one that compares versions itself (`upgrades`).
 *
 * A POSIX builder that fails calls osr_die: a half-installed program is not
 * something to limp on from. A Windows builder warns and returns 0, because
 * its caller in lib/pkg.c reports and carries on.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#include "buildkit.h"
#include "cmds.h"
#include "module.h"

/* ===========================================================================
 * 1. the artifact helpers
 *
 * No I/O, so the rules that decide which file gets downloaded and what it is
 * can be asserted without a network, on any host.
 * ======================================================================== */

int osr_glob_match(const char *pattern, const char *text) {
    const char *p = pattern;
    const char *t = text;
    const char *star = NULL;
    const char *retry = NULL;

    while (*t != '\0') {
        if (*p == '*') {
            star = p;
            p++;
            retry = t;
        } else if (*p == *t) {
            p++;
            t++;
        } else if (star != NULL) {
            /* backtrack: let the last '*' swallow one more character */
            p = star + 1;
            retry++;
            t = retry;
        } else {
            return 0;
        }
    }

    while (*p == '*') p++;
    return *p == '\0';
}

/* ends_with_ci -- case-insensitive suffix test, without depending on a
 * platform's _stricmp in this portable half of the file. */
static int ends_with_ci(const char *text, const char *suffix) {
    unsigned long tlen = (unsigned long)strlen(text);
    unsigned long slen = (unsigned long)strlen(suffix);
    unsigned long i;

    if (slen > tlen) return 0;
    text += tlen - slen;

    for (i = 0; i < slen; i++) {
        char a = text[i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

osr_artifact_kind osr_artifact_kind_of_file(const char *filename) {
    if (ends_with_ci(filename, ".zip")) return OSR_ARTIFACT_ZIP;
    if (ends_with_ci(filename, ".msi")) return OSR_ARTIFACT_MSI;
    if (ends_with_ci(filename, ".exe")) return OSR_ARTIFACT_EXE;
    return OSR_ARTIFACT_AUTO;
}

int osr_parse_artifact_spec(const char *spec, osr_artifact_kind *kind,
                            char *args, unsigned long args_sz, char *source,
                            unsigned long source_sz) {
    /* Over 40 lines: a kind table, then the kind and its switches. */
    static const struct {
        const char *name;
        osr_artifact_kind kind;
    } kinds[] = { { "zip", OSR_ARTIFACT_ZIP },
                  { "exe", OSR_ARTIFACT_EXE },
                  { "msi", OSR_ARTIFACT_MSI },
                  { "setup", OSR_ARTIFACT_SETUP } };
    const char *colon;
    const char *comma;
    unsigned long head_len;
    unsigned long name_len;
    unsigned long i;

    *kind = OSR_ARTIFACT_AUTO;
    args[0] = '\0';
    source[0] = '\0';

    if (spec == NULL || spec[0] == '\0') return 0;

    /* A plain URL puts "https" before the first ':' and a gh source puts
     * "gh", neither of which is a kind, so an unprefixed spec falls through
     * untouched. */
    colon = strchr(spec, ':');
    if (colon != NULL) {
        head_len = (unsigned long)(colon - spec);
        comma = memchr(spec, ',', head_len);
        name_len = (comma != NULL) ? (unsigned long)(comma - spec) : head_len;

        for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            if (name_len != (unsigned long)strlen(kinds[i].name)) continue;
            if (strncmp(spec, kinds[i].name, name_len) != 0) continue;

            *kind = kinds[i].kind;

            /* `setup,/S,/NORESTART:` */
            if (comma != NULL) {
                unsigned long args_len = head_len - name_len - 1;
                if (args_len >= args_sz) return 0;
                memcpy(args, comma + 1, args_len);
                args[args_len] = '\0';
                for (i = 0; i < args_len; i++) {
                    if (args[i] == ',') args[i] = ' ';
                }
            }

            spec = colon + 1;
            break;
        }
    }

    if (spec[0] == '\0' || strlen(spec) >= source_sz) return 0;
    strcpy(source, spec);
    return 1;
}

int osr_pick_release_asset(const char *json, const char *pattern, char *out,
                           unsigned long out_sz) {
    static const char key[] = "\"browser_download_url\"";
    const char *p = json;

    out[0] = '\0';

    for (;;) {
        const char *start;
        const char *end;
        unsigned long len;

        p = strstr(p, key);
        if (p == NULL) return 0;
        p += sizeof(key) - 1;

        while (*p == ' ' || *p == '\t' || *p == ':') p++;
        if (*p != '"') continue;

        start = p + 1;
        end = strchr(start, '"');
        if (end == NULL) return 0;

        len = (unsigned long)(end - start);
        if (len < out_sz) {
            memcpy(out, start, len);
            out[len] = '\0';
            if (osr_glob_match(pattern, osr_basename(out))) return 1;
            out[0] = '\0';
        }

        p = end + 1;
    }
}

/* ===========================================================================
 * 2. release versions and URLs, for the builders of both systems
 * ======================================================================== */

int bld_tag_newer(const char *a, const char *b) {
    const char *p = a, *q = b;

    if (*p == 'v') p++;
    if (*q == 'v') q++;
    for (;;) {
        long x = atol(p), y = atol(q);
        if (x != y) return x > y;
        p = strchr(p, '.');
        q = strchr(q, '.');
        if (p == NULL) return 0; /* equal, or a is shorter */
        if (q == NULL) return 1;
        p++;
        q++;
    }
}

int bld_version_plan(const char *name, const char *have, const char *want) {
    if (strcmp(have, want) == 0) {
        osr_info_installed(name, want);
        return 0;
    }
    if (*have == '\0') {
        osr_infof("installing %s %s", name, want);
    } else if (bld_tag_newer(want, have)) {
        osr_infof("upgrading %s %s -> %s", name, have, want);
    } else {
        /* A distro or a dev build ahead of the release: never downgrade. */
        osr_infof("%s %s is newer than the release %s - keeping it", name, have,
                  want);
        return 0;
    }
    return 1;
}

const char *bld_tag_bare(const Str *tag) {
    const char *t = str_text(tag);
    return t + (t[0] == 'v' ? 1 : 0);
}

void bld_gh_asset(Str *out, const char *repo, const Str *tag,
                  const char *asset) {
    str_setz(out, "https://github.com/", repo, "/releases/download/",
             str_text(tag), "/", asset, (const char *)NULL);
}

/* ===========================================================================
 * 3. the registry and the command, on both systems
 * ======================================================================== */

/* tables -- every group's registry, searched in this order. */
static const Builder *const tables[] = {
#ifdef _WIN32
    bld_apps, bld_win
#else
    bld_apps, bld_release, bld_vendor, bld_opt, bld_source
#endif
};
#define TABLE_COUNT (sizeof(tables) / sizeof(tables[0]))

/* lookup -- the registry row named fn, NULL when there is none. */
static const Builder *lookup(const char *fn) {
    const Builder *b;
    size_t i;
    for (i = 0; i < TABLE_COUNT; i++) {
        for (b = tables[i]; b->name != NULL; b++)
            if (strcmp(b->name, fn) == 0) return b;
    }
    return NULL;
}

int osr_build_has(const char *fn) { return lookup(fn) != NULL; }

int osr_build_app(const char *name) {
    static const char prefix[] = "provide_";
    const Builder *b;

    for (b = bld_apps; b->name != NULL; b++)
        if (strcmp(b->name + sizeof(prefix) - 1, name) == 0) return 1;
    return 0;
}

int osr_build_upgrades(const char *fn) {
    const Builder *b = lookup(fn);
    return b != NULL && b->upgrades;
}

int osr_build_needs_admin(const char *fn) {
    const Builder *b = lookup(fn);
    return b != NULL && b->needs_admin;
}

int osr_build_run(const char *fn) {
    const Builder *b = lookup(fn);

    if (osr_theme_only()) return osr_theme_only_skip("provide_*");
    if (b == NULL) return 0;
    return b->fn();
}

/* build_usage -- the `osr build` usage on stderr; returns 2. */
static int build_usage(void) {
    fputs("usage: osr build <subcommand> [args]\n\n", stderr);
    fputs("  list             the builders this build carries\n", stderr);
    fputs("  has <fn>         whether a builder of that name exists\n", stderr);
    fputs("  run <fn>         run it\n", stderr);
    return 2;
}

int osr_build_main(int argc, char **argv) {
    const Builder *b;
    size_t i;

    if (argc < 2) return build_usage();
    if (strcmp(argv[1], "list") == 0 && argc == 2) {
        for (i = 0; i < TABLE_COUNT; i++) {
            for (b = tables[i]; b->name != NULL; b++) printf("%s\n", b->name);
        }
        return 0;
    }
    if (strcmp(argv[1], "has") == 0 && argc == 3)
        return osr_build_has(argv[2]) ? 0 : 1;
    if (strcmp(argv[1], "run") == 0 && argc == 3) {
        if (!osr_build_has(argv[2])) {
            fprintf(stderr, "osr build: no builder named '%s'\n", argv[2]);
            return 1;
        }
        return osr_build_run(argv[2]) ? 0 : 1;
    }
    return build_usage();
}
