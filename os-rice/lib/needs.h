/* lib/needs.h -- what a module or a rice needs of the machine, checked before
 * it changes anything (§10).
 *
 * A need is a fact, an operator and a value: OSR_NEED("glibc", ">=", "2.35",
 * NEED_FAIL). A module states its own in its file (lib/module.h); a rice
 * writes the same thing as a `require:` line, which lib/preflight.c parses.
 *
 *   compared with == != < <= > >=
 *     kernel    the running kernel
 *     windows   the Windows build number: 10240 is the first Windows 10
 *     glibc     the C library's version; none on musl
 *     release   the distro's version (== and != take the codename too)
 *     ram       installed memory, in GiB: `24GiB`, the unit for the reader
 *     disk      free space for /opt, the same
 *   compared with == and !=
 *     arch init distro pkg virt libc cpu desktop admin
 *     session   x11 or wayland; any other session is not known to be wrong
 *     cmd       a command on PATH
 *     module    another module, which runs first: met when it can run here
 *     kmod      a kernel driver: built in, loaded or loadable
 *     gpu       `present`
 *
 * A value may list alternatives with `|`: == holds when any of them does, and
 * != when none does. Two needs of one module are both required.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_NEEDS_H
#define OSR_NEEDS_H

#include "common.h"

/* What an unmet need means. */
typedef enum {
    NEED_OK,
    NEED_SKIP, /* not meant for this system: skipped, and that is success */
    NEED_FAIL, /* meant for it and cannot work: skipped, and that is not */
    NEED_WARN, /* may not work: said, and installed anyway */
    NEED_HINT  /* about the running session, which a rice may be about to
                * replace: said only for a module asked for by name */
} NeedLevel;

/* osr_need_met -- 1 when the machine satisfies `fact op value`. A fact or an
 * operator this build does not know warns and counts as met. Reads the
 * OSR_* facts, so it runs after osr_detect. */
int osr_need_met(const char *fact, const char *op, const char *value);

/* osr_needs_check -- check module's needs, saying each unmet one: NEED_SKIP
 * or NEED_FAIL at the first that rules it out, else NEED_OK. A need for
 * Administrator prompts for it first. */
NeedLevel osr_needs_check(const char *module);

/* osr_needs_modules -- add the modules that module's rows need at this level
 * (NEED_OK: at any) to the lines of out. Not those they need in turn. */
void osr_needs_modules(Str *out, const char *module, NeedLevel level);

/* osr_needs_distro -- can module be meant for the distro that OSR_PKG and
 * OSR_DISTRO name now, which has glibc or not? Its other needs are of one
 * machine. */
int osr_needs_distro(const char *module, int glibc);

/* osr_needs_hints -- say what of module may not work in the session running
 * now. */
void osr_needs_hints(const char *module);

/* osr_mark -- append text ("OK", "NOK") in the color OSR_<NAME> and the spaces
 * that fill its column. */
void osr_mark(Str *out, const char *text, const char *color_name);

/* osr_needs_list -- append one line per need of module and of the modules it
 * needs (NULL: of every one)
 * with whether this machine meets it, in columns, and its own version where
 * versions are compared. */
void osr_needs_list(Str *out, const char *module);

#endif /* OSR_NEEDS_H */
