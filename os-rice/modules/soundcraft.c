/* modules/soundcraft.c -- SoundCraft, audio editing.
 * The vendor's native package (lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

OSR_MODULE("soundcraft", soundcraft, OSR_BOTH, NOT_THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)
OSR_RELEASE(soundcraft, "SoundCraft", "storytold/soundcraft", "craft-deps",
            "soundcraft-{version}-linux-{arch}{pkg}",
            "soundcraft-{version}-windows-{arch}.msi", RELEASE_PACKAGE)
OSR_PACKAGES(soundcraft, "Installing SoundCraft", "soundcraft")
