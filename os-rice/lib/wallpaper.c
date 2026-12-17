/* lib/wallpaper.c -- `osr wallpaper`, the command behind wallpaper.sh: set or
 * query the wallpaper of the current theme (DESIGN section 6a).
 *
 *   osr wallpaper                print the wallpaper in use
 *   osr wallpaper --list         print the library
 *   osr wallpaper <path>         make <path> the wallpaper of the current theme
 *   osr wallpaper --next         step to the next image in the library
 *
 * There is no wallpaper logic of its own here at all: install, record,
 * set-live, library and choose are lib/config.c's, and the only one of them
 * that has two bodies is the painting itself. What is here is an option loop,
 * the current-theme resolution, and four small actions over that library --
 * which is why it is its own command rather than a mode of `osr install`:
 * this is not an install.
 *
 * What this front end must do is stated in test/unit_c/wallpaper_test.c.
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

static const char *root_dir(void) { return env_str("OSR_ROOT", "."); }

/* usage -- ASCII only, hence "SS6a" for the section sign: D-2 says every byte
 * written to the terminal is 7-bit. */
static void usage(void) {
    fputs(
        "wallpaper.sh - set or query the wallpaper of the current theme (SS6a).\n",
        stdout);
    fputs("\n", stdout);
    fputs("  wallpaper.sh                 print the wallpaper in use\n",
          stdout);
    fputs(
        "  wallpaper.sh --list          print the library (theme images + ~/Pictures/Wallpapers)\n",
        stdout);
    fputs(
        "  wallpaper.sh <path>          make <path> the wallpaper of the current theme\n",
        stdout);
    fputs(
        "  wallpaper.sh --next          step to the next image in the library\n",
        stdout);
    fputs("\n", stdout);
    fputs(
        "Separate from install.sh because it is not an install: no modules run, no\n",
        stdout);
    fputs("layers are rewritten.\n", stdout);
}

static void print_line(const char *text, const char *dflt) {
    fputs((text != NULL && *text != '\0') ? text : dflt, stdout);
    fputc('\n', stdout);
}

/* resolve_theme -- the current theme decides which wallpapers are on offer and
 * which key the choice is stored under. With no theme applied yet, the default;
 * with one recorded that no longer exists, a fatal error rather than a silent
 * fallback -- the library it would offer would be another theme's. */
static void resolve_theme(void) {
    Str theme, dir;

    str_init(&theme);
    osr_state_get(&theme, "theme");
    if (theme.len == 0) str_addz(&theme, env_str("OSR_DEFAULT_THEME", "xin"));
    if (!osr_theme_exists(str_text(&theme)))
        osr_die("recorded theme '%s' no longer exists (see: osr themes)",
                str_text(&theme));

    str_init(&dir);
    str_addzz(&dir, root_dir(), "/themes/", str_text(&theme),
              (const char *)NULL);
    osr_setenv("OSR_THEME", str_text(&theme));
    osr_setenv("OSR_THEME_DIR", str_text(&dir));
    str_freev(&dir, &theme, (Str *)NULL);
}

/* next_in_library -- the wrap-around step a single hotkey cycles wallpapers
 * with. The current image is matched by BASENAME, because the library holds the
 * theme's copy and ~/Pictures/Wallpapers' copy of the same file under one name;
 * a current one that is not in the library (or none at all) starts at the
 * first.
 *
 * The library is walked a line at a time, so a path containing a space stays
 * one entry. */
static void next_in_library(Str *out) {
    Str lib, cur, cur_base, first, base;
    size_t pos = 0;
    Line l;
    int take = 0;

    str_init(&lib);
    osr_wallpaper_library(&lib);

    str_init(&cur);
    osr_theme_wallpaper(&cur);
    str_init(&cur_base);
    base_of(&cur_base, str_text(&cur));

    str_initv(&first, &base, (Str *)NULL);
    while (next_line(str_text(&lib), lib.len, &pos, &l)) {
        Str img;
        str_init(&img);
        str_add(&img, l.start, l.len);
        if (first.len == 0) str_add(&first, str_text(&img), img.len);
        if (take) {
            str_add(out, str_text(&img), img.len);
            str_free(&img);
            break;
        }
        str_reset(&base);
        base_of(&base, str_text(&img));
        if (cur.len > 0 && strcmp(str_text(&base), str_text(&cur_base)) == 0)
            take = 1;
        str_free(&img);
    }
    if (out->len == 0) str_add(out, str_text(&first), first.len);

    str_freev(&base, &first, &cur_base, &cur, &lib, (Str *)NULL);
}

int osr_wallpaper_main(int argc, char **argv) {
    const char *user = "";
    const char *action = "show";
    const char *target = "";
    int i;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--user") == 0) {
            if (i + 1 >= argc) osr_die("--user needs a name");
            user = argv[++i];
        } else if (strcmp(a, "--list") == 0) {
            action = "list";
        } else if (strcmp(a, "--next") == 0) {
            action = "next";
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage();
            return 0;
        } else if (a[0] == '-') {
            osr_die("unknown option: %s", a);
        } else {
            action = "set";
            target = a;
        }
    }

    osr_resolve_user(user);
    resolve_theme();

    if (strcmp(action, "show") == 0) {
        Str cur;
        str_init(&cur);
        osr_theme_wallpaper(&cur);
        print_line(str_text(&cur), "(none)");
        str_free(&cur);
        return 0;
    }

    if (strcmp(action, "list") == 0) {
        Str lib;
        str_init(&lib);
        osr_wallpaper_library(&lib);
        fwrite(str_text(&lib), 1, lib.len, stdout);
        str_free(&lib);
        return 0;
    }

    if (strcmp(action, "next") == 0) {
        Str next, installed;

        str_init(&next);
        next_in_library(&next);
        if (next.len == 0)
            osr_die("no wallpapers found for theme '%s'",
                    env_str("OSR_THEME", ""));

        str_init(&installed);
        osr_choose_wallpaper(&installed, str_text(&next));
        str_free(&installed);
        print_line(str_text(&next), "");
        str_free(&next);
        return 0;
    }

    /* set */
    if (!osr_path_taken(target)) osr_die("no such file: %s", target);
    {
        Str installed;
        str_init(&installed);
        osr_choose_wallpaper(&installed, target);
        str_free(&installed);
    }
    osr_successf("wallpaper set for theme '%s': %s", env_str("OSR_THEME", ""),
                 target);
    return 0;
}
