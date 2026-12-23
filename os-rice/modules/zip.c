/* modules/zip.c -- zip + unzip archivers. POSIX, C89. */
#include "../lib/module.h"

OSR_MODULE("zip", zip, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(zip, "Installing zip and unzip", "zip unzip")
