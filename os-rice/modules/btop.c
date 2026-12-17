/* modules/btop.c -- btop resource monitor + dotfiles config. Native on every
 * target except Debian 11 (bullseye), which gets the upstream static binary
 * via a facet row in apt.map. Config is split by ownership (§5), same shape as
 * foot/ghostty:
 *
 *   btop.conf    dotfiles-owned (10-layer), overwritten on update
 *   btop.theme   rice-owned palette (90-layer), swapped on rice switch (§6),
 *                falling back to the dotfiles default when a rice ships none
 *
 * btop.conf carries `color_theme = "rice"`, which btop resolves to the theme
 * named rice.theme in ~/.config/btop/themes - so the palette layer swaps
 * independently of the base config.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>

int osrm_btop(void) {
    static const char *const pkgs[] = { "btop", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing btop", pkgs);

    /* btop's GPU box is vendor-blind everywhere except Intel: NVML and ROCm SMI
     * hand it NVIDIA and AMD utilisation with no permissions at all, while an
     * Intel iGPU only publishes engine busy-time through the i915 perf PMU --
     * a privileged perf_event_open. Without CAP_PERFMON btop logs "Intel GPU:
     * Failed to initialize PMU" and the card is simply absent from the display,
     * with no error on screen. Granted here rather than in gpu-drivers because
     * that module runs before this one, when there is no btop to grant it to.
     * The capability is dropped when the package is upgraded, so this step is
     * also what restores it on the next run.
     *
     * OSR_GPU_VENDOR is empty when the module is run on its own without
     * detection in front of it (`osr module run btop`); that skips the grant,
     * and a full run puts it back. */
    if (strstr(env_str("OSR_GPU_VENDOR", ""), "Intel") != NULL)
        (void)osr_setcap("cap_perfmon+ep", "btop");

    ok = osr_install_dotfile("btop/btop.conf", ".config/btop/btop.conf") && ok;

    /* One theme file under a fixed name, so btop.conf can point at it without
     * knowing which theme is current. The theme's own version wins; the
     * dotfiles one is the fallback for a theme that ships none. */
    str_init(&dst);
    str_addzz(&dst, osr_mod_home(), "/.config/btop/themes/rice.theme",
              (const char *)NULL);
    if (!osr_install_theme_layer("btop", "btop.theme", str_text(&dst)))
        ok = osr_install_dotfile("btop/btop.theme",
                                 ".config/btop/themes/rice.theme")
             && ok;
    str_free(&dst);
    return ok;
}
