/* modules/foot.c -- foot terminal + JetBrains Mono Nerd Font + layered config.
 * ONE copy, POSIX, distro-agnostic (was linux-rhel/modules/foot.sh, bash). The
 * package goes through pkg_install/pkgmap; the font is a best-effort cosmetic
 * asset (warn, never fail a run); config is split by ownership (§5):
 *
 * foot.ini          dotfiles-owned (10-layer) - overwritten on update
 * foot-colors.ini   rice-owned theme (90-layer) - swapped on rice switch (§6),
 * falling back to the dotfiles default when a rice ships none
 *
 * foot.ini carries `include=~/.config/foot/foot-colors.ini`, so the palette
 * layer swaps independently of the base config - the §5 split applied to a DE
 * config.
 *
 * The Nerd Font install is the shared, best-effort lib/fonts.sh helper (also
 * used by starship/wezterm) - one copy of the download-unzip-register logic.
 * Base config (dotfiles-owned, overwrite-on-update §5).
 * Palette (rice-owned theme, swapped on switch §6). Rice override wins; the
 * dotfiles default covers a rice that ships no palette. install_foot_palette,
 * not install_layer: the palette section was renamed in foot 1.26, so the file
 * is adapted to the foot that was just installed.
 *
 * Was modules/foot.sh; what it must do is stated in the C tests
 * under test/unit_c/ rather than diffed against a recording. C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"
#include "../lib/fonts.h"

#include <stddef.h>
#include <unistd.h>

static int nerd_font(void *ctx) {
    return osr_install_nerd_font((const char *)ctx);
}

int osrm_foot(void) {
    static const char *const pkgs[] = { "foot", "unzip", "fontconfig", NULL };
    Str src, dst, pal;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing foot terminal", pkgs);
    ok = osr_step("Installing JetBrains Mono Nerd Font", nerd_font,
                  (void *)"JetBrainsMono")
         && ok;

    str_initv(&src, &dst, &pal, (Str *)NULL);
    str_addzz(&src, osr_mod_dotfiles(), "/foot/foot.ini", (const char *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/foot/foot.ini",
              (const char *)NULL);
    ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;

    /* The palette goes through install_foot_palette, not install_layer: foot
     * renamed its colour sections between releases, and the adapter is what
     * makes one theme file work on both. */
    str_setz(&dst, osr_mod_home(), "/.config/foot/foot-colors.ini",
             (const char *)NULL);
    if (osr_theme_source(&pal, "foot", "foot-colors.ini", &is_temp)) {
        ok = osr_install_foot_palette(str_text(&pal), str_text(&dst)) && ok;
        if (is_temp) (void)unlink(str_text(&pal));
    } else {
        str_setz(&src, osr_mod_dotfiles(), "/foot/foot-colors.ini",
                 (const char *)NULL);
        if (file_exists(str_text(&src)))
            ok = osr_install_foot_palette(str_text(&src), str_text(&dst)) && ok;
    }
    str_freev(&src, &dst, &pal, (Str *)NULL);
    return ok;
}
