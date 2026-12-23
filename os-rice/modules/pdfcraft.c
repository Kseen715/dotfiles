/* modules/pdfcraft.c -- PdfCraft, PDF editing.
 * The vendor's native package (lib/build_apps.c); a rerun
 * installs a newer release.
 *
 * C89, both systems.
 */
#include "../lib/module.h"

OSR_MODULE("pdfcraft", pdfcraft, OSR_BOTH, NOT_THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)
OSR_RELEASE(pdfcraft, "PdfCraft", "storytold/pdfcraft", "craft-deps",
            "pdfcraft-{version}-linux-{arch}{pkg}",
            "pdfcraft-{version}-windows-{arch}.msi", RELEASE_PACKAGE)
OSR_PACKAGES(pdfcraft, "Installing PdfCraft", "pdfcraft")
