/* modules/gh.c -- GitHub CLI. Native-first: the package is `github-cli` on
 * arch/alpine/void and `gh` on fedora/Debian/Ubuntu (resolved by pkgmap). Only
 * Debian 11 (bullseye) lacks it -> GitHub's own apt repo via an apt.map row.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("gh", gh, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(gh, "Installing GitHub CLI", "gh git")
