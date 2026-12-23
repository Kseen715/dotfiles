/* modules/ghostty.c -- Ghostty terminal + JetBrains Mono Nerd Font + layered
 * config. Native-first: native on arch/void and recent Ubuntu; elsewhere a
 * community binary (Fedora COPR, ghostty-ubuntu .deb) and, as the last resort,
 * built from source with a bootstrapped Zig toolchain (source:provide_ghostty
 * via pkgmap). The source build is heavy (a full Zig compile) and is a
 * real-desktop concern (§9), not container-tested.
 *
 * Config is split by ownership (§5), same shape as foot:
 *
 *   config          dotfiles-owned (10-layer), overwritten on update; carries
 *                   the ssh-comfort settings (terminfo, OSC 52 clipboard) and
 *                   the background opacity
 *   ghostty-theme   rice-owned palette (90-layer), swapped on rice switch
 *                   (§6), falling back to the dotfiles default when a rice
 *                   ships none
 *
 * `config` ends with `config-file = ?ghostty-theme`, so the palette layer swaps
 * independently of the base. The '?' keeps a missing palette from being a
 * startup error.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/fonts.h"

#include <stddef.h>

OSR_MODULE("ghostty", ghostty, OSR_POSIX, THEMABLE)

static const char GSK_CAIRO_SCRIPT[] =
    "sed -i \"/^GSK_RENDERER=/d\" /etc/environment\n"
    "printf \"GSK_RENDERER=cairo\\n\" >>/etc/environment\n";

/* version_line -- the version in `ghostty +version` output, stripped of its
 * leading `Version:` and its padding, first such line only. Appends nothing
 * when no line announces one; the caller then reads the version as "0". */
static void version_line(Str *out, const char *text) {
    size_t len = strlen(text);
    size_t pos = 0;
    Line line;

    while (next_line(text, len, &pos, &line)) {
        size_t i;
        if (line.len < 8) continue;
        if (line.start[0] != 'V' && line.start[0] != 'v') continue;
        if (strncmp(line.start + 1, "ersion:", 7) != 0) continue;
        i = 8;
        while (i < line.len && line.start[i] == ' ') i++;
        str_add(out, line.start + i, line.len - i);
        return;
    }
}

/* split_ver -- major and minor of a dotted version. With no dot the WHOLE
 * string is both halves, so "1" reads as 1.1. A pair that is not all digits,
 * or two empty halves, reads as 0.0. */
static void split_ver(const char *ver, int *major, int *minor) {
    const char *dot = strchr(ver, '.');
    const char *rest = (dot != NULL) ? dot + 1 : ver;
    const char *dot2 = strchr(rest, '.');
    size_t mlen = (dot != NULL) ? (size_t)(dot - ver) : strlen(ver);
    size_t nlen = (dot2 != NULL) ? (size_t)(dot2 - rest) : strlen(rest);
    size_t i;

    *major = 0;
    *minor = 0;
    if (mlen == 0 && nlen == 0) return;
    for (i = 0; i < mlen; i++)
        if (ver[i] < '0' || ver[i] > '9') return;
    for (i = 0; i < nlen; i++)
        if (rest[i] < '0' || rest[i] > '9') return;
    for (i = 0; i < mlen; i++) *major = *major * 10 + (ver[i] - '0');
    for (i = 0; i < nlen; i++) *minor = *minor * 10 + (rest[i] - '0');
}

/* shell_features -- the shell-integration-features value the installed
 * Ghostty understands, from `ghostty +version`; "" below 1.1. Warns below
 * 1.2, which lacks the ssh features. Returns a static string. */
static const char *shell_features(void) {
    Str out, ver;
    char *argv[3];
    const char *features = "";
    int major, minor;

    str_initv(&out, &ver, (Str *)NULL);
    argv[0] = (char *)"ghostty";
    argv[1] = (char *)"+version";
    argv[2] = NULL;
    (void)osr_run_capture(argv, &out);
    version_line(&ver, str_text(&out));
    if (ver.len == 0) str_addc(&ver, '0');
    split_ver(str_text(&ver), &major, &minor);

    if (major > 1 || (major == 1 && minor >= 2)) {
        features = "ssh-env,ssh-terminfo,sudo";
    } else {
        /* Below 1.1 nothing is safe to name, and an empty file leaves every
         * feature on its default. */
        if (major == 1 && minor >= 1) features = "sudo";
        osr_warnf(
            "ghostty %s predates ssh-env/ssh-terminfo (1.2+): remote TERM fixes are off",
            str_text(&ver));
    }
    str_freev(&out, &ver, (Str *)NULL);
    return features;
}

/* wslg_software_gsk -- set GSK_RENDERER=cairo in /etc/environment under
 * WSLg, where both accelerated GSK backends leave stale glyphs in the
 * titlebar. Returns 1, also off WSL. */
static int wslg_software_gsk(void) {
    char *argv[4];

    /* /etc/environment is the only file both launch paths read (the WSLg
     * shortcut runs /usr/bin/ghostty with no shell and no desktop file), and
     * OSR_VIRT keeps it off a real desktop, where `gl` is right and cheaper. */
    if (strcmp(env_str("OSR_VIRT", "none"), "wsl") != 0) return 1;
    argv[0] = (char *)"sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)GSK_CAIRO_SCRIPT;
    argv[3] = NULL;
    return osr_run_step_root(
        "Ghostty: software GSK renderer (WSLg titlebar artifact)", argv);
}

int osrm_ghostty(void) {
    static const char *const pkgs[] = { "ghostty", "unzip", "fontconfig",
                                        NULL };
    Str dst, line;
    const char *features;
    int ok;

    ok = osr_pkg_install_step("Installing Ghostty", pkgs);
    ok = osr_step_nerd_font() && ok;

    ok = osr_install_dotfile("ghostty/config", ".config/ghostty/config") && ok;

    /* One value Ghostty does not know and it discards the whole
     * shell-integration-features key, with a config error in every window,
     * so the file names only what this build knows. Rewritten every run, so
     * an upgrade can turn the ssh features on. */
    features = shell_features();
    str_initv(&dst, &line, (Str *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/ghostty", (const char *)NULL);
    ok = osr_mkdir_p(str_text(&dst)) && ok;
    str_addz(&dst, "/ghostty-features");
    if (*features != '\0')
        str_addzz(&line, "shell-integration-features = ", features, "\n",
                  (const char *)NULL);
    (void)osr_write_user(str_text(&dst), str_text(&line));

    str_setz(&dst, osr_mod_home(), "/.config/ghostty/ghostty-theme",
             (const char *)NULL);
    if (!osr_install_theme_layer("ghostty", "ghostty-theme", str_text(&dst)))
        ok = osr_install_dotfile("ghostty/ghostty-theme",
                                 ".config/ghostty/ghostty-theme")
             && ok;

    ok = wslg_software_gsk() && ok;
    str_freev(&dst, &line, (Str *)NULL);
    return ok;
}
