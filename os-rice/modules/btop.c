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

OSR_MODULE("btop", btop, OSR_POSIX, THEMABLE)

int osrm_btop(void) {
    static const char *const pkgs[] = { "btop", NULL };
    Str dst;
    int ok;

    ok = osr_pkg_install_step("Installing btop", pkgs);

    /* An Intel iGPU publishes engine busy-time only through the i915 perf PMU,
     * a privileged perf_event_open: without CAP_PERFMON btop logs "Intel GPU:
     * Failed to initialize PMU" and shows no GPU (NVIDIA and AMD need no
     * permission). Granted here, not in gpu-drivers, which runs before btop is
     * installed; an upgrade drops the capability and the next run restores it.
     * OSR_GPU_VENDOR is empty without detection (`osr module run btop`), which
     * skips the grant until a full run. */
    if (strstr(env_str("OSR_GPU_VENDOR", ""), "Intel") != NULL)
        (void)osr_setcap("cap_perfmon+ep", "btop");

    ok = osr_install_dotfile("btop/btop.conf", ".config/btop/btop.conf") && ok;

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
