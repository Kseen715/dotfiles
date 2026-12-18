/* modules/oh-my-posh.c -- oh-my-posh: package, the Nerd Font its glyphs need,
 * and its theme-owned prompt definition. Windows only.
 *
 * It is not the active prompt: Starship is, and this module runs
 * modules/starship.c, because the pwsh profile wires the prompt up with
 * `starship init powershell`. oh-my-posh stays installed as a fallback with
 * its own theme file still painted (see the commented init line in
 * PowerShell7-profile).
 *
 * The theme file is a literal file, never rendered, and falls back to the
 * 'osr-rice' theme's copy when the requested theme ships none: osr-rice is the
 * only prompt defined, and a theme without one wants that rather than none.
 *
 * It lands in oh-my-posh's own themes directory, which only oh-my-posh can
 * name: $POSH_THEMES_PATH if the installer set it, else scoop's prefix for the
 * package, else the directory the binary sits in. A guessed path writes a file
 * nothing reads.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/fonts.h"
#include "../lib/render.h"

#include <stddef.h>
#include <string.h>

#ifdef _WIN32

int osrm_starship(void);

/* scoop_themes_dir -- <scoop prefix oh-my-posh>/themes into out, left empty
 * when scoop names no prefix. scoop's layout is not reconstructed by hand. */
static void scoop_themes_dir(Str *out) {
    Str prefix;
    char *argv[4];

    str_init(&prefix);
    argv[0] = (char *)"scoop";
    argv[1] = (char *)"prefix";
    argv[2] = (char *)"oh-my-posh";
    argv[3] = NULL;
    if (osr_run_capture(argv, &prefix)) {
        str_trim_trailing(&prefix, '\n');
        str_trim_trailing(&prefix, '\r');
        if (prefix.len > 0)
            str_addzz(out, str_text(&prefix), "/themes", (const char *)NULL);
    }
    str_free(&prefix);
}

/* posh_themes_dir -- oh-my-posh's own themes directory into out (reset
 * first), asked in the three places it can be, most authoritative first.
 * Empty when none of them names a directory that exists. */
static void posh_themes_dir(Str *out) {
    const char *env = env_str("POSH_THEMES_PATH", "");
    Str exe;
    char dir[OSR_PATH_MAX];

    str_reset(out);
    if (*env != '\0' && dir_exists(env)) {
        str_addz(out, env);
        return;
    }

    if (osr_have_cmd("scoop")) {
        scoop_themes_dir(out);
        if (out->len > 0 && dir_exists(str_text(out))) return;
        str_reset(out);
    }

    /* Beside the binary: where a winget or manual install leaves them. */
    str_init(&exe);
    if (osr_path_lookup("oh-my-posh", &exe)) {
        osr_dirname(str_text(&exe), dir, sizeof(dir));
        str_addzz(out, dir, "/themes", (const char *)NULL);
    }
    str_free(&exe);
    if (out->len > 0 && !dir_exists(str_text(out))) str_reset(out);
}

/* install_fallback -- install the osr-rice theme's prompt at dst for a theme
 * that ships none. 0, with a warning, when osr-rice has none either. */
static int install_fallback(const char *theme_file, const char *dst) {
    Str src;
    int ok = 0;

    str_init(&src);
    str_addzz(&src, osr_mod_root(), "/themes/osr-rice/config/oh-my-posh/",
              theme_file, (const char *)NULL);
    if (file_exists(str_text(&src))) {
        osr_warnf("oh-my-posh: theme '%s' ships no prompt; using 'osr-rice', "
                  "the only one defined so far",
                  osr_mod_theme());
        ok = osr_install_file(str_text(&src), dst);
    } else {
        osr_warnf("oh-my-posh: no prompt to install -- theme '%s' ships none "
                  "and themes/osr-rice/config/oh-my-posh/ has none either",
                  osr_mod_theme());
    }
    str_free(&src);
    return ok;
}

int osrm_oh_my_posh(void) {
    static const char *const pkgs[] = { "oh-my-posh", NULL };
    static const char *const theme_file = "M365Princess++.omp.json";
    Str themes_dir, dst, src;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing oh-my-posh", pkgs);
    ok = osr_step_nerd_font() && ok;

    /* The engine the prompt actually runs on. */
    if (!osrm_starship()) ok = 0;

    str_init(&themes_dir);
    posh_themes_dir(&themes_dir);
    if (themes_dir.len == 0) {
        osr_warn(
            "oh-my-posh: could not resolve its themes directory; is oh-my-posh installed?");
        str_free(&themes_dir);
        return 0;
    }

    str_init(&dst);
    str_addzz(&dst, str_text(&themes_dir), "/", theme_file, (const char *)NULL);

    str_init(&src);
    if (osr_theme_source(&src, "oh-my-posh", theme_file, &is_temp)) {
        ok = osr_install_file(str_text(&src), str_text(&dst)) && ok;
        if (is_temp) remove(str_text(&src));
        osr_successf("oh-my-posh: themed as '%s' -> %s", osr_mod_theme(),
                     str_text(&dst));
    } else {
        ok = install_fallback(theme_file, str_text(&dst)) && ok;
    }

    str_freev(&src, &dst, &themes_dir, (Str *)NULL);
    return ok;
}

#else /* !_WIN32 */

/* Nothing on POSIX initializes oh-my-posh: the zsh prompt is Starship's,
 * wired up by the theme-owned 90-theme.zsh. */
int osrm_oh_my_posh(void) { return 0; }

#endif /* _WIN32 */
