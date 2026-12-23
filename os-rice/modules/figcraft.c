/* modules/figcraft.c -- FigCraft, interface design.
 * The vendor's native package (lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

OSR_MODULE("figcraft", figcraft, OSR_BOTH, NOT_THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)
OSR_RELEASE(figcraft, "FigCraft", "storytold/figcraft", "craft-deps",
            "figcraft-{version}-linux-{arch}{pkg}",
            "figcraft-{version}-windows-{arch}.msi", RELEASE_PACKAGE)
OSR_PACKAGES(figcraft, "Installing FigCraft", "figcraft")
