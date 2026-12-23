/* modules/codecs.c -- GStreamer stack, ffmpeg and hardware video decode
 * (i3-sugg §3.7). GStreamer is what GTK apps, browsers-via-portal and most
 * desktop media players decode through; ffmpeg is what everything else shells
 * out to.
 *
 * The VA-API driver is picked from the detected GPU vendor (OSR_GPU_VENDOR, set
 * by lib/detect.c) - installing all of them works but drags in three vendors'
 * userspace for nothing. Verify afterwards with `vainfo` / `vdpauinfo`.
 *
 * C89.
 */
#include "../lib/module.h"
#include "../lib/common.h"

#include <stddef.h>
#include <string.h>

OSR_MODULE("codecs", codecs, OSR_POSIX, NOT_THEMABLE)

/* add_vaapi_drivers -- append to hw (n entries so far, room for max) the
 * VA-API/VDPAU drivers for each vendor in the OSR_GPU_VENDOR word list; a
 * laptop with switchable graphics has two, and wants both. Words past the
 * room are ignored. Returns 1 when any vendor was recognised. */
static int add_vaapi_drivers(const char **hw, size_t *n, size_t max) {
    const char *p = env_str("OSR_GPU_VENDOR", "");
    Str word;
    int seen = 0;

    str_init(&word);
    /* Room for two more names and the NULL. */
    while (*p != '\0' && *n + 3 <= max) {
        str_reset(&word);
        while (is_space(*p)) p++;
        while (*p != '\0' && !is_space(*p)) str_addc(&word, *p++);
        if (strcmp(str_text(&word), "Intel") == 0) {
            hw[(*n)++] = "intel-media-driver";
            hw[(*n)++] = "libva-intel-driver";
            seen = 1;
        } else if (strcmp(str_text(&word), "AMD") == 0) {
            hw[(*n)++] = "libva-mesa-driver";
            hw[(*n)++] = "mesa-vdpau";
            seen = 1;
        } else if (strcmp(str_text(&word), "NVIDIA") == 0) {
            hw[(*n)++] = "nvidia-vaapi-driver";
            hw[(*n)++] = "libva-mesa-driver";
            seen = 1;
        }
    }
    str_free(&word);
    return seen;
}

int osrm_codecs(void) {
    static const char *const gst[] = {
        "gstreamer",           "gst-plugins-base", "gst-plugins-good",
        "gst-plugins-bad",     "gst-plugins-ugly", "gst-libav",
        "gst-plugin-pipewire", "ffmpeg",           NULL
    };
    /* The vendor-neutral half, always installed. */
    static const char *const common[] = {
        "libva",       "libvdpau",  "vulkan-icd-loader",
        "libva-utils", "vdpauinfo", NULL
    };
    const char *hw[16];
    size_t n = 0, i;
    int ok;

    ok = osr_pkg_install_step("Installing GStreamer + ffmpeg", gst);

    for (i = 0; common[i] != NULL; i++) hw[n++] = common[i];
    if (!add_vaapi_drivers(hw, &n, sizeof(hw) / sizeof(hw[0]))) {
        /* mesa covers everything else that has a VA-API/VDPAU path at all, and
         * costs nothing where the hardware has none. */
        hw[n++] = "libva-mesa-driver";
        hw[n++] = "mesa-vdpau";
        osr_info(
            "no Intel/AMD/NVIDIA GPU detected - installing the mesa VA-API/VDPAU drivers");
    }
    hw[n] = NULL;
    return osr_pkg_install_step("Installing hardware video decode", hw) && ok;
}
