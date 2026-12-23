/* modules/foot.c -- foot terminal + JetBrains Mono Nerd Font + layered config.
 * The font is a best-effort cosmetic asset (warn, never fail a run); config is
 * split by ownership (§5):
 *
 *   foot.ini          dotfiles-owned (10-layer), overwritten on update
 *   foot-colors.ini   rice-owned theme (90-layer), swapped on rice switch
 *                     (§6), falling back to the dotfiles default when a rice
 *                     ships none
 *
 * foot.ini carries `include=~/.config/foot/foot-colors.ini`, so the palette
 * layer swaps independently of the base config.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"
#include "../lib/config.h"
#include "../lib/render.h"
#include "../lib/fonts.h"

#include <stddef.h>
#include <unistd.h>

OSR_MODULE("foot", foot, OSR_POSIX, THEMABLE)
OSR_NEED("session", "==", "wayland", NEED_HINT)

int osrm_foot(void) {
    static const char *const pkgs[] = { "foot", "unzip", "fontconfig", NULL };
    Str src, dst, pal;
    int is_temp = 0;
    int ok;

    ok = osr_pkg_install_step("Installing foot terminal", pkgs);
    ok = osr_step_nerd_font() && ok;

    str_initv(&src, &dst, &pal, (Str *)NULL);
    str_addzz(&src, osr_mod_dotfiles(), "/foot/foot.ini", (const char *)NULL);
    str_addzz(&dst, osr_mod_home(), "/.config/foot/foot.ini",
              (const char *)NULL);
    ok = osr_install_layer(str_text(&src), str_text(&dst)) && ok;

    /* osr_install_foot_palette, not osr_install_layer: foot renamed its colour
     * sections between releases, and the adapter makes one theme file work on
     * both. */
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
