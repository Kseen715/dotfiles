/* modules/copyq.c -- clipboard manager, the X11 replacement for cliphist
 * (i3-sugg §2.1). Not optional on X11: a selection is owned by the process that
 * made it, so closing the source app destroys what you copied. CopyQ owns the
 * selection on everyone's behalf.
 *
 * Void spells it CopyQ (xbps.map carries the row); xsel covers the PRIMARY
 * selection for scripts that expect it.
 *
 * CopyQ paints its own item list from a theme .ini, not from the Qt palette
 * (theme-owned, §6b). The theme is installed as a loadable preset under
 * themes/ and applied as well: the preset alone leaves the stock Qt
 * blue-on-white list until someone loads it in Preferences > Appearance.
 *
 * CopyQ keeps the active appearance in copyq.conf's [Theme] section (loading a
 * preset copies the keys in) and rewrites that file wholesale, so the apply
 * replaces the [Theme] block in place. Everything outside it (tabs, commands,
 * tray behaviour) is the user's and is carried through untouched.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <stdlib.h>

OSR_MODULE("copyq", copyq, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "x11", NEED_HINT)

/* apply_theme -- replace the [Theme] section of conf (created when absent)
 * with the keys of the preset at theme, as OSR_USER. 1 on success. */
static int apply_theme(const char *conf, const char *theme) {
    /* One shell for the whole read-modify-write of a file CopyQ also writes:
     * several commands would widen the window in which both are mid-edit. The
     * awk keeps everything but the [Theme] section (which ends at the next
     * [Header] or at EOF); our block goes in without comments, which CopyQ
     * would drop anyway. */
    static const char rewrite[] =
        "_conf=$1\n"
        "_theme=$2\n"
        "_tmp=$_conf.osr-new\n"
        "awk \"BEGIN { keep = 1 } /^\\[/ { keep = (\\$0 != \\\"[Theme]\\\") } keep\" \"$_conf\" >\"$_tmp\"\n"
        "printf \"\\n\" >>\"$_tmp\"\n"
        "grep -v \"^[[:space:]]*#\" \"$_theme\" | grep -v \"^[[:space:]]*$\" >>\"$_tmp\"\n"
        "mv -f \"$_tmp\" \"$_conf\"\n";
    char *argv[7];

    if (!file_exists(conf)) {
        argv[0] = (char *)"touch";
        argv[1] = (char *)conf;
        argv[2] = NULL;
        (void)osr_run_user(argv);
    }
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)rewrite;
    argv[3] = (char *)"sh";
    argv[4] = (char *)conf;
    argv[5] = (char *)theme;
    argv[6] = NULL;
    return osr_run_step_user("Applying the CopyQ theme", argv);
}

/* restart_copyq -- restart a running CopyQ: it reads copyq.conf at start and
 * rewrites it at exit, so a running instance would both ignore the new theme
 * and clobber it on logout. */
static void restart_copyq(void) {
    char *argv[4];

    argv[0] = (char *)"pgrep";
    argv[1] = (char *)"-x";
    argv[2] = (char *)"copyq";
    argv[3] = NULL;
    if (osr_run_user_quiet(argv) != 0) return;
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)"copyq exit >/dev/null 2>&1 || true";
    argv[3] = NULL;
    (void)osr_run_user(argv);
    argv[2] = (char *)"copyq >/dev/null 2>&1 &";
    (void)osr_run_user(argv);
}

int osrm_copyq(void) {
    static const char *const pkgs[] = { "copyq", "xclip", "xsel", NULL };
    Str dir, theme, conf;
    int ok;

    ok = osr_pkg_install_step("Installing CopyQ", pkgs);

    str_initv(&dir, &theme, &conf, (Str *)NULL);
    str_addzz(&dir, osr_mod_home(), "/.config/copyq", (const char *)NULL);
    str_addzz(&theme, str_text(&dir), "/themes/osr.ini", (const char *)NULL);
    str_addzz(&conf, str_text(&dir), "/copyq.conf", (const char *)NULL);
    (void)osr_install_theme_layer("copyq", "theme.ini", str_text(&theme));

    if (file_exists(str_text(&theme))) {
        ok = osr_mkdir_p(str_text(&dir)) && ok;
        ok = apply_theme(str_text(&conf), str_text(&theme)) && ok;
        restart_copyq();
    }
    str_freev(&dir, &theme, &conf, (Str *)NULL);
    return ok;
}
