/* modules/photocraft.c -- PhotoCraft, image editing.
 * The vendor's native package (lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

OSR_MODULE("photocraft", photocraft, OSR_BOTH, NOT_THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)
OSR_RELEASE(photocraft, "PhotoCraft", "storytold/photocraft", "craft-deps",
            "photocraft-{version}-linux-{arch}{pkg}",
            "photocraft-{version}-windows-{arch}.msi", RELEASE_PACKAGE)
OSR_PACKAGES(photocraft, "Installing PhotoCraft", "photocraft")
