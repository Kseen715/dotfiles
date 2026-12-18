/* lib/wallpaper.c -- `osr wallpaper`, the command behind wallpaper.sh: set or
 * query the wallpaper of the current theme (§6a).
 *
 *   osr wallpaper                print the wallpaper in use
 *   osr wallpaper --list         print the library
 *   osr wallpaper <path>         make <path> the wallpaper of the current theme
 *   osr wallpaper --next         step to the next image in the library
 *
 * The wallpaper logic (install, record, set live, library, choose) is
 * lib/config.c's; here are the option loop, the current-theme resolution and
 * four actions over that library. Its own command, not a mode of `osr
 * install`, because this is not an install. test/unit_c/wallpaper_test.c
 * states what it must do.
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

/* usage -- print the help text to stdout. */
static void usage(void) {
    fputs("wallpaper.sh - set or query the wallpaper of the current theme.\n",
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

/* print_line -- text and a newline on stdout, dflt when text is empty. */
static void print_line(const char *text, const char *dflt) {
    fputs((text != NULL && *text != '\0') ? text : dflt, stdout);
    fputc('\n', stdout);
}

/* resolve_theme -- export OSR_THEME and OSR_THEME_DIR for the recorded theme,
 * $OSR_DEFAULT_THEME when none is. Fatal when the recorded one no longer
 * exists: falling back would offer another theme's library. */
static void resolve_theme(void) {
    Str theme, dir;

    str_init(&theme);
    osr_state_get(&theme, "theme");
    if (theme.len == 0) str_addz(&theme, env_str("OSR_DEFAULT_THEME", "xin"));
    if (!osr_theme_exists(str_text(&theme)))
        osr_die("recorded theme '%s' no longer exists (see: osr themes)",
                str_text(&theme));

    str_init(&dir);
    str_addzz(&dir, osr_mod_root(), "/themes/", str_text(&theme),
              (const char *)NULL);
    osr_setenv("OSR_THEME", str_text(&theme));
    osr_setenv("OSR_THEME_DIR", str_text(&dir));
    str_freev(&dir, &theme, (Str *)NULL);
}

/* next_in_library -- append the library image after the current wallpaper to
 * out, wrapping around; the first image when the current one is unset or not
 * in the library. Matched by basename: the library lists the theme's copy and
 * the ~/Pictures/Wallpapers copy of one image under the same name. */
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

/* show_wallpaper -- print the current theme's wallpaper, "(none)" if unset. */
static void show_wallpaper(void) {
    Str cur;
    str_init(&cur);
    osr_theme_wallpaper(&cur);
    print_line(str_text(&cur), "(none)");
    str_free(&cur);
}

/* list_library -- print the current theme's library, one image per line. */
static void list_library(void) {
    Str lib;
    str_init(&lib);
    osr_wallpaper_library(&lib);
    fwrite(str_text(&lib), 1, lib.len, stdout);
    str_free(&lib);
}

/* step_wallpaper -- choose the next image in the library and print it. Fatal
 * when the library is empty. */
static void step_wallpaper(void) {
    Str next, installed;

    str_initv(&next, &installed, (Str *)NULL);
    next_in_library(&next);
    if (next.len == 0)
        osr_die("no wallpapers found for theme '%s'", env_str("OSR_THEME", ""));
    osr_choose_wallpaper(&installed, str_text(&next));
    print_line(str_text(&next), "");
    str_freev(&next, &installed, (Str *)NULL);
}

/* set_wallpaper -- choose target as the current theme's wallpaper. Fatal when
 * it does not exist. */
static void set_wallpaper(const char *target) {
    Str installed;

    if (!osr_path_taken(target)) osr_die("no such file: %s", target);
    str_init(&installed);
    osr_choose_wallpaper(&installed, target);
    str_free(&installed);
    osr_successf("wallpaper set for theme '%s': %s", env_str("OSR_THEME", ""),
                 target);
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
    if (strcmp(action, "show") == 0)
        show_wallpaper();
    else if (strcmp(action, "list") == 0)
        list_library();
    else if (strcmp(action, "next") == 0)
        step_wallpaper();
    else
        set_wallpaper(target);
    return 0;
}
