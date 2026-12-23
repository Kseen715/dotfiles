/* modules/pipewire.c -- PipeWire audio stack, replacing PulseAudio/JACK. The
 * mirror image of modules/pulseaudio.c on Arch: the two are mutually exclusive,
 * and listing one removes the other.
 *
 * shortcut: no osr_service_enable, the units are per-user and socket-activated
 * by the packages; enable pipewire if a headless or system-wide setup ever
 * needs it.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("pipewire", pipewire, OSR_POSIX, NOT_THEMABLE)
OSR_NEED("pkg", "==", "apt|dnf|pacman", NEED_SKIP)

/* remove_pulseaudio -- take the old stack out ahead of the install, where the
 * package manager does not do it as part of that. */
static int remove_pulseaudio(void) {
    static const char *const old[] = {
        "pulseaudio",      "pulseaudio-ctl",  "pulseaudio-equalizer",
        "pulseaudio-jack", "pulseaudio-lirc", "pulseaudio-rtp",
        "jack2",           "jack2-dbus",      NULL
    };
    char *swap[] = { (char *)"dnf",
                     (char *)"swap",
                     (char *)"-y",
                     (char *)"pulseaudio",
                     (char *)"pipewire-pulseaudio",
                     NULL };
    const char *mgr = osr_mod_pkg();

    if (strcmp(mgr, "pacman") == 0)
        return osr_pkg_remove_step("Removing PulseAudio/JACK", old);
    /* One transaction: a plain removal takes the desktop that needs a sound
     * server along. apt swaps the two by itself. */
    if (strcmp(mgr, "dnf") == 0 && osr_pkg_native_installed("pulseaudio"))
        return osr_run_step_root("Replacing PulseAudio", swap);
    return 1;
}

int osrm_pipewire(void) {
    static const char *const pkgs[] = { "pipewire",
                                        "pipewire-pulse",
                                        "pipewire-alsa",
                                        "pipewire-jack",
                                        "wireplumber",
                                        "pipewire-audio",
                                        NULL };
    int ok;

    ok = remove_pulseaudio();
    ok = osr_pkg_install_step("Installing PipeWire + WirePlumber", pkgs) && ok;
    if (osr_pkg_native_installed("pulseaudio"))
        osr_warn("PulseAudio is still installed, as this release's desktop "
                 "depends on it - it may keep the sound to itself");
    return ok;
}
