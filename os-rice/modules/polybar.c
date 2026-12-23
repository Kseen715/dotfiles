/* modules/polybar.c -- polybar status bar, the X11 replacement for waybar
 * (i3-sugg §2). Config split (§5): config.ini + modules.ini are dotfiles-owned
 * (bar geometry, module definitions, the `include-file` lines) and colors.ini
 * is rice-owned, so a rice switch repaints the bar without touching its layout.
 *
 * Companions the shipped modules invoke: pamixer (volume), playerctl (MPRIS),
 * brightnessctl (backlight), lm_sensors (temps), gsimplecal (date popup). They
 * are listed here rather than in the config so a missing binary is an install
 * error, not a silently blank module.
 *
 * The custom/script modules in modules.ini name their helper scripts by
 * absolute path, so a bar whose scripts did not land shows empty modules
 * rather than an error: the scripts are installed with the config, not
 * separately.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <dirent.h>
#include <string.h>

OSR_MODULE("polybar", polybar, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

/* install_scripts -- the .sh files of the dotfiles' polybar/scripts into
 * <dir>/scripts, executable: a script that is not is a bar segment that
 * silently stays empty. 0 when an install failed; no scripts dir is success. */
static int install_scripts(const char *dir) {
    Str src, sdir, from, to;
    DIR *d;
    struct dirent *e;
    int ok = 1;

    str_initv(&src, &sdir, &from, &to, (Str *)NULL);
    str_addzz(&src, osr_mod_dotfiles(), "/polybar/scripts", (const char *)NULL);
    if (!dir_exists(str_text(&src))) goto out;

    str_addzz(&sdir, dir, "/scripts", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&sdir));
    d = opendir(str_text(&src));
    if (d == NULL) goto out;
    while ((e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        if (n < 4 || strcmp(e->d_name + n - 3, ".sh") != 0) continue;
        str_setz(&from, str_text(&src), "/", e->d_name, (const char *)NULL);
        str_setz(&to, str_text(&sdir), "/", e->d_name, (const char *)NULL);
        if (!file_exists(str_text(&from))) continue;
        ok = osr_install_layer(str_text(&from), str_text(&to)) && ok;
        (void)osr_chmod("+x", to.p, 0);
    }
    closedir(d);
out:
    str_freev(&src, &sdir, &from, &to, (Str *)NULL);
    return ok;
}

int osrm_polybar(void) {
    static const char *const pkgs[] = { "polybar",    "pamixer",    "playerctl",
                                        "lm_sensors", "gsimplecal", NULL };
    static const char *const files[] = { "config.ini", "modules.ini",
                                         "launch.sh", NULL };
    Str dir, src, dst;
    size_t i;
    int ok;

    ok = osr_pkg_install_step("Installing polybar", pkgs);

    str_initv(&dir, &src, &dst, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/polybar", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dir)) && ok;

    for (i = 0; files[i] != NULL; i++) {
        str_setz(&src, osr_mod_dotfiles(), "/polybar/", files[i],
                 (const char *)NULL);
        str_setz(&dst, str_text(&dir), "/", files[i], (const char *)NULL);
        if (file_exists(str_text(&src)))
            ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;
    }
    str_setz(&dst, str_text(&dir), "/launch.sh", (const char *)NULL);
    if (file_exists(str_text(&dst))) (void)osr_chmod("+x", dst.p, 0);

    ok = install_scripts(str_text(&dir)) && ok;

    str_setz(&dst, str_text(&dir), "/colors.ini", (const char *)NULL);
    (void)osr_install_theme_layer("polybar", "colors.ini", str_text(&dst));

    str_freev(&dir, &src, &dst, (Str *)NULL);
    return ok;
}
