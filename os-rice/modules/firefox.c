/* modules/firefox.c -- Firefox + a low-RAM prefs layer + the rice's colors.
 *
 * Config split (§5), through Mozilla's two profile-level hooks:
 *
 *   user.js                 dotfiles-owned (10): the low-memory tuning.
 *                           Re-applied at every start, overwritten on update.
 *   chrome/userChrome.css   rice-owned (90): chrome colors, swapped on
 *                           switch.
 *
 * Both land in every profile (osr_install_mozilla_layer walks profiles.ini):
 * a profile directory has a random name. user.js rather than prefs.js, which
 * the browser rewrites on exit.
 *
 * The low-RAM set (dotfiles config/firefox/user.js) targets what dominates
 * Firefox's RSS on a small machine: the number of content processes, and how
 * many back/forward page states are kept in memory.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"

#include <stddef.h>
#include <unistd.h>

OSR_MODULE("firefox", firefox, OSR_POSIX, THEMABLE)

/* Firefox's own profile roots after the classic ~/.mozilla/firefox, which it
 * still prefers when it exists:
 *
 *   ~/.config/mozilla/firefox   XDG base directories, the default from 154 on:
 *                               a machine that first ran 154+ has only this.
 *                               Spelled from OSR_HOME, not $XDG_CONFIG_HOME:
 *                               this module runs as root, where that points
 *                               at /root.
 *   ~/snap, ~/.var/app          a sandboxed build keeps its profile inside the
 *                               sandbox. Ubuntu's `firefox` deb is a snap stub.
 */
static const char *const alt_roots[] = {
    "/.config/mozilla/firefox", "/snap/firefox/common/.mozilla/firefox",
    "/.var/app/org.mozilla.firefox/.mozilla/firefox", NULL
};

/* profile_root -- the profile root Firefox reads, into root: the classic one
 * when it exists, else the first alternative that does, else the classic one.
 * A wrong guess installs into a directory the browser never reads. */
static void profile_root(Str *root) {
    Str alt;
    size_t i;

    str_setz(root, osr_mod_home(), "/.mozilla/firefox", (const char *)NULL);
    if (dir_exists(str_text(root))) return;
    str_init(&alt);
    for (i = 0; alt_roots[i] != NULL; i++) {
        str_setz(&alt, osr_mod_home(), alt_roots[i], (const char *)NULL);
        if (!dir_exists(str_text(&alt))) continue;
        str_setz(root, str_text(&alt), (const char *)NULL);
        osr_infof("profile root is %s (not the classic ~/.mozilla/firefox)",
                  str_text(root));
        break;
    }
    str_free(&alt);
}

/* ensure_profile -- create the first profile under root when there is none,
 * so this run's layers have somewhere to land (osr_install_mozilla_layer only
 * warns without one). -CreateProfile is headless and writes the profiles.ini
 * the browser adopts on its first start. Returns 1. */
static int ensure_profile(const char *root) {
    Str profiles;
    char *argv[4];
    int ok = 1;

    str_init(&profiles);
    osr_mozilla_profiles(&profiles, root);
    if (profiles.len == 0 && osr_have_cmd("firefox")) {
        argv[0] = (char *)"sh";
        argv[1] = (char *)"-c";
        argv[2] = (char *)"firefox -CreateProfile default-release "
                          ">/dev/null 2>&1 || true";
        argv[3] = NULL;
        ok = osr_run_step_user(
            "Firefox: creating the initial profile (none exists yet)", argv);
    }
    str_free(&profiles);
    return ok;
}

/* warn_unstyled -- warn for each profile under root without a
 * chrome/userChrome.css: Firefox ignores a missing one silently, and one
 * unstyled profile of two reads as "the theme is broken". */
static void warn_unstyled(const char *root) {
    Str profiles, path;
    size_t pos = 0;
    Line line;

    str_initv(&profiles, &path, (Str *)NULL);
    osr_mozilla_profiles(&profiles, root);
    while (next_line(str_text(&profiles), profiles.len, &pos, &line)) {
        str_reset(&path);
        str_add(&path, line.start, line.len);
        str_addz(&path, "/chrome/userChrome.css");
        if (!file_exists(str_text(&path)))
            osr_warnf(
                "userChrome.css did not land in %.*s - Firefox there stays unstyled",
                (int)line.len, line.start);
    }
    str_freev(&profiles, &path, (Str *)NULL);
}

int osrm_firefox(void) {
    static const char *const pkgs[] = { "firefox", NULL };
    Str root, js, css;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing Firefox", pkgs);

    str_initv(&root, &js, &css, (Str *)NULL);
    profile_root(&root);
    str_addzz(&js, osr_mod_dotfiles(), "/firefox/user.js", (const char *)NULL);
    if (!file_exists(str_text(&js))) str_reset(&js);
    (void)osr_theme_source(&css, "firefox", "userChrome.css", &is_temp);

    /* Without this line a missing theme half reports success and leaves
     * Firefox with the prefs applied and the colors not. */
    if (css.len == 0)
        osr_warnf(
            "no Firefox theme layer: neither themes/%s/config/firefox/userChrome.css "
            "nor a rendered firefox/userChrome.css.tmpl - Firefox keeps its default chrome",
            *osr_mod_theme() != '\0' ? osr_mod_theme() : "?");

    /* Before the layers, so this run installs into the new profile. */
    ok = ensure_profile(str_text(&root)) && ok;
    if (js.len > 0 || css.len > 0)
        ok = osr_install_mozilla_layer(str_text(&root), str_text(&js),
                                       str_text(&css))
             && ok;
    if (css.len > 0) warn_unstyled(str_text(&root));
    if (is_temp && css.len > 0) (void)unlink(str_text(&css));

    str_freev(&root, &js, &css, (Str *)NULL);
    return ok;
}
