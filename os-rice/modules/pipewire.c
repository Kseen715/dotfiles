/* modules/pipewire.c -- PipeWire audio stack, replacing PulseAudio/JACK. The
 * mirror image of modules/pulseaudio.c: the two are mutually exclusive, and
 * listing one removes the other. Package names are Arch's; the swap is
 * pacman-only.
 *
 * shortcut: no osr_service_enable, the units are per-user and socket-activated
 * by the Arch packages; enable pipewire if a headless or system-wide setup
 * ever needs it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

int osrm_pipewire(void) {
    static const char *const old[] = {
        "pulseaudio",      "pulseaudio-ctl",  "pulseaudio-equalizer",
        "pulseaudio-jack", "pulseaudio-lirc", "pulseaudio-rtp",
        "jack2",           "jack2-dbus",      NULL
    };
    static const char *const pkgs[] = { "pipewire",
                                        "pipewire-pulse",
                                        "pipewire-alsa",
                                        "pipewire-jack",
                                        "wireplumber",
                                        "pipewire-audio",
                                        NULL };
    int ok;

    if (strcmp(osr_mod_pkg(), "pacman") != 0) {
        osr_info("PipeWire swap is Arch-only - skipping");
        return 1;
    }
    ok = osr_pkg_remove_step("Removing PulseAudio/JACK", old);
    return osr_pkg_install_step("Installing PipeWire + WirePlumber", pkgs)
           && ok;
}
