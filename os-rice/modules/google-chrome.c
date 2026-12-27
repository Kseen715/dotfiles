/* modules/google-chrome.c -- Google Chrome: Google's own repository on
 * Debian, Ubuntu and Fedora, its .deb unpacked on Void, the AUR on Arch, winget
 * on Windows.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("google-chrome", google_chrome, OSR_BOTH, NOT_THEMABLE)
/* arm64 is the Windows spelling: on Linux the repository is amd64 only.
 * glibc: what the .deb depends on. */
OSR_NEED("arch", "==", "x86_64|arm64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.25", NEED_FAIL)
OSR_PACKAGES(google_chrome, "Installing Google Chrome", "google-chrome")
