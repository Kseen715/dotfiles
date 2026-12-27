/* lib/fonts.c -- install a Nerd Font. See lib/fonts.h.
 *
 * Two bodies, because installing a font is two different acts: on POSIX a
 * directory of files plus the fontconfig index, on Windows a registered
 * object, handed to a package manager that knows how to register one.
 *
 * Not done on Windows: a fallback for a machine with neither scoop nor choco
 * (download the zip, register each .ttf through Shell.Application). It has
 * no data source for "which asset for which font" short of scraping the
 * release JSON, and scoop and choco cover the realistic case.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <string.h>

/* ci_find -- strstr, case-insensitively, over exactly n bytes of hay. */
static const char *ci_find(const char *hay, size_t n, const char *needle) {
    size_t need = strlen(needle);
    size_t i;
    size_t j;

    if (need == 0) return hay;
    if (n < need) return NULL;
    for (i = 0; i + need <= n; i++) {
        for (j = 0; j < need; j++) {
            char a = hay[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
        }
        if (j == need) return hay + i;
    }
    return NULL;
}

#ifdef _WIN32

#include "fonts.h"
#include "module.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* to_lower_bounded -- src in ASCII lower case into dst, cut to fit dst_sz. */
static void to_lower_bounded(char *dst, unsigned long dst_sz, const char *src) {
    unsigned long i;
    unsigned long len = (unsigned long)strlen(src);
    if (len >= dst_sz) len = dst_sz - 1;
    for (i = 0; i < len; i++) {
        char c = src[i];
        dst[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    dst[len] = '\0';
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* registry_has_font_substring -- does a value name under root's installed
 * fonts key contain name, case-insensitively? */
static int registry_has_font_substring(HKEY root, const char *name) {
    HKEY hKey;
    DWORD index;
    int found;

    if (RegOpenKeyExA(root,
                      "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
                      0, KEY_READ, &hKey)
        != ERROR_SUCCESS) {
        return 0;
    }

    found = 0;
    for (index = 0;; index++) {
        char value_name[256];
        DWORD value_name_len = sizeof(value_name);
        if (RegEnumValueA(hKey, index, value_name, &value_name_len, NULL, NULL,
                          NULL, NULL)
            != ERROR_SUCCESS) {
            break;
        }
        if (ci_find(value_name, strlen(value_name), name) != NULL) {
            found = 1;
            break;
        }
    }

    RegCloseKey(hKey);
    return found;
}

/* HKCU holds the per-user fonts of Windows 10 1809 and later. */
int osr_font_installed(const char *name) {
    return registry_has_font_substring(HKEY_LOCAL_MACHINE, name)
           || registry_has_font_substring(HKEY_CURRENT_USER, name);
}

/* run_line -- system(cmd), recorded in the action log first. */
static int run_line(const char *cmd) {
    osr_log_action("[RUN]", cmd);
    return system(cmd);
}

int osr_install_nerd_font(const char *name) {
    char cmd[300];
    char lower[128];

    if (name == NULL || *name == '\0') name = "JetBrainsMono";
    if (osr_font_installed(name)) return 1;

    /* The terminal may be older than scoop. */
    if (!osr_have_cmd("scoop")) osr_pkg_refresh();
    if (osr_have_cmd("scoop")) {
        run_line("scoop bucket add nerd-fonts");
        if (osr_copy_bounded(cmd, sizeof(cmd), "scoop install nerd-fonts/")
            && osr_append_bounded(cmd, sizeof(cmd), name)
            && osr_append_bounded(cmd, sizeof(cmd), "-NF")
            && run_line(cmd) == 0)
            return 1;
    }

    if (osr_have_cmd("choco")) {
        to_lower_bounded(lower, sizeof(lower), name);
        sprintf(cmd, "choco install nerd-fonts-%s -y", lower);
        if (run_line(cmd) == 0) return 1;
    }

    osr_warnf("%s Nerd Font: neither scoop nor choco could install it", name);
    return 0;
}

int osr_fonts_main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "install") == 0) {
        return osr_install_nerd_font(NULL) ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "install") == 0) {
        return osr_install_nerd_font(argv[2]) ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "installed") == 0) {
        return osr_font_installed(argv[2]) ? 0 : 1;
    }
    fputs("usage: osr fonts <subcommand> [name]\n\n", stderr);
    fputs("  install [name]     install a Nerd Font (default: JetBrainsMono)\n",
          stderr);
    fputs("  installed <name>   exit 0 when a matching family is registered\n",
          stderr);
    return 2;
}

#else /* !_WIN32 */

#include "archive.h"
#include "fonts.h"
#include "module.h"
#include "cmds.h"
#include "fetch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NERD_FONT_RELEASES \
    "https://github.com/ryanoasis/nerd-fonts/releases/download/"

/* family_in -- `grep -qi "<name>.*Nerd"` over one line: an fc-list entry or a
 * font filename (JetBrainsMonoNerdFont-Bold.ttf) alike. */
static int family_in(const char *s, size_t len, const char *name) {
    const char *at = ci_find(s, len, name);
    if (at == NULL) return 0;
    at += strlen(name);
    return ci_find(at, (size_t)(s + len - at), "Nerd") != NULL;
}

/* any_line_matches -- newline-separated text, one family_in probe per line. */
static int any_line_matches(const Str *text, const char *name) {
    size_t pos = 0;
    Line line;

    while (next_line(str_text(text), text->len, &pos, &line)) {
        if (family_in(line.start, line.len, name)) return 1;
    }
    return 0;
}

/* font_registered -- does fontconfig already know this family? */
static int font_registered(const char *name) {
    char *argv[2];
    Str listing;
    int hit;

    if (!osr_have_cmd("fc-list")) return 0;

    argv[0] = (char *)"fc-list";
    argv[1] = NULL;
    str_init(&listing);
    (void)osr_run_user_capture(argv, &listing);
    hit = any_line_matches(&listing, name);
    str_free(&listing);
    return hit;
}

/* font_unpacked -- are this family's files already in dir? A headless box has
 * no fc-list, and without this every run would re-download a 120 MiB zip. */
static int font_unpacked(const char *name, const char *dir) {
    Str names;
    int hit;

    str_init(&names);
    osr_list_dir(&names, dir, NULL, NULL);
    hit = any_line_matches(&names, name);
    str_free(&names);
    return hit;
}

/* pick_ttf -- set pick to the family's first .ttf in dir, in the order of
 * want; pick stays empty when there is none. */
static void pick_ttf(Str *pick, const char *name, const char *dir,
                     const char *const want[]) {
    Str names;
    size_t i;

    str_init(&names);
    osr_list_dir(&names, dir, NULL, NULL);
    for (i = 0; want[i] != NULL && pick->len == 0; i++) {
        size_t pos = 0;
        Line line;
        while (next_line(str_text(&names), names.len, &pos, &line)) {
            if (ci_find(line.start, line.len, name) == NULL) continue;
            if (ci_find(line.start, line.len, want[i]) == NULL) continue;
            str_setz(pick, dir, "/", (const char *)NULL);
            str_add(pick, line.start, line.len);
            break;
        }
    }
    str_free(&names);
}

/* termux_font -- on Termux, copy one .ttf of the family to ~/.termux/font.ttf,
 * the only font its terminal reads (it never asks fontconfig), and reload the
 * terminal. Best-effort; runs on both exits of the installer, because fonts
 * on disk are not the terminal pointing at one. */
static void termux_font(const char *name, const char *dir) {
    /* Mono first: its advance widths are the terminal's cell. */
    static const char *const want[] = { "NerdFontMono-Regular.ttf",
                                        "NerdFont-Regular.ttf", NULL };
    Str pick, dst;
    char *argv[2];

    if (!osr_on_termux()) return;

    str_initv(&pick, &dst, (Str *)NULL);
    pick_ttf(&pick, name, dir, want);
    if (pick.len == 0) {
        osr_warnf(
            "no %s Nerd Font .ttf in %s for ~/.termux/font.ttf - skipping",
            name, dir);
    } else {
        str_addzz(&dst, osr_mod_home(), "/.termux/font.ttf",
                  (const char *)NULL);
        /* An identical file is a skip: a reload redraws the terminal and
         * clears its scrollback. */
        if (!osr_files_equal(str_text(&pick), str_text(&dst))) {
            if (!osr_copy_file(str_text(&pick), str_text(&dst))) {
                osr_warnf("failed to install %s - skipping", str_text(&dst));
            } else if (osr_have_cmd("termux-reload-settings")) {
                argv[0] = (char *)"termux-reload-settings";
                argv[1] = NULL;
                (void)osr_run_user_quiet(argv);
            }
        }
    }
    str_freev(&pick, &dst, (Str *)NULL);
}

/* fetch_font -- download the family's release zip, unpack it into dir as the
 * user and refresh fontconfig; a failure warns. The zip is always removed. */
static void fetch_font(const char *name, const char *dir) {
    Str url, zip;
    char *argv[4];
    OsrExtract ex;
    int ok;

    str_initv(&url, &zip, (Str *)NULL);
    str_addzz(&url, NERD_FONT_RELEASES,
              env_str("OSR_NERD_FONT_VERSION", "v3.4.0"), "/", name, ".zip",
              (const char *)NULL);
    str_addzz(&zip, env_str("TMPDIR", "/tmp"), "/", name, "-",
              (const char *)NULL);
    str_addl(&zip, (long)getpid());
    str_addz(&zip, ".zip");
    (void)osr_mkdir_p(dir);

    ok = osr_fetch_download(str_text(&url), str_text(&zip), 0);
    if (!ok) {
        osr_warnf("failed to download %s Nerd Font (%s) - skipping", name,
                  str_text(&url));
    } else {
        osr_extract_init(&ex);
        ex.archive = str_text(&zip);
        ex.dest_dir = dir;
        ex.quiet = 1;
        ex.as_user = 1;
        ok = osr_extract(&ex);
        if (!ok) osr_warnf("failed to unzip %s Nerd Font - skipping", name);
    }
    remove(str_text(&zip)); /* before fc-cache, the slow part */

    if (ok && osr_have_cmd("fc-cache")) {
        argv[0] = (char *)"fc-cache";
        argv[1] = (char *)"-f";
        argv[2] = (char *)dir;
        argv[3] = NULL;
        (void)osr_run_user_quiet(argv);
    }
    str_freev(&url, &zip, (Str *)NULL);
}

/* family_of -- the family inside the release zip called name: the Cascadia
 * license reserves that font's name, so its patched copies carry another. */
static const char *family_of(const char *name) {
    if (strcmp(name, "CascadiaCode") == 0) return "CaskaydiaCove";
    if (strcmp(name, "CascadiaMono") == 0) return "CaskaydiaMono";
    return name;
}

int osr_install_nerd_font(const char *name) {
    const char *family;
    Str dir;

    if (osr_theme_only()) return osr_theme_only_skip("install_nerd_font");

    if (name == NULL || *name == '\0') name = "JetBrainsMono";

    str_init(&dir);
    str_addzz(&dir, osr_mod_home(), "/.local/share/fonts", (const char *)NULL);

    family = family_of(name);
    if (font_registered(family) || font_unpacked(family, str_text(&dir)))
        osr_info_installed(name, "Nerd Font");
    else
        fetch_font(name, str_text(&dir));

    termux_font(family, str_text(&dir));
    str_free(&dir);
    return 1;
}

int osr_fonts_main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "nerd") == 0)
        return osr_install_nerd_font(NULL) ? 0 : 1;
    if (argc == 3 && strcmp(argv[1], "nerd") == 0)
        return osr_install_nerd_font(argv[2]) ? 0 : 1;

    fputs("usage: osr fonts nerd [family]\n", stderr);
    return 2;
}

#endif /* _WIN32 */

/* nerd_font -- osr_step's body: install the Nerd Font named by ctx. */
static int nerd_font(void *ctx) {
    return osr_install_nerd_font((const char *)ctx);
}

int osr_step_nerd_font(void) {
    return osr_step("Installing JetBrains Mono Nerd Font", nerd_font,
                    (void *)"JetBrainsMono");
}
