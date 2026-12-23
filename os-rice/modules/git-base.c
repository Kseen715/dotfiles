/* modules/git-base.c -- git + core CLI tools (git, wget, editors, man). The
 * base every later module and the user relies on. Native everywhere.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("git-base", git_base, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(git_base, "Installing git and base CLI tools",
             "git wget nano vim man-db")
