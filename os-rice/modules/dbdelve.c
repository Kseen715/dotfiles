/* modules/dbdelve.c -- DBDelve, a database client: the AUR package on Arch, the
 * upstream release elsewhere (lib/build_apps.c), which also
 * updates itself. Its connections and settings are user data, left alone (§5).
 *
 * C89, both systems.
 */
#include "../lib/module.h"

OSR_MODULE("dbdelve", dbdelve, OSR_BOTH, NOT_THEMABLE)
/* glibc: the newest symbol version the release asks for (objdump -T). */
OSR_NEED("arch", "==", "x86_64|aarch64", NEED_FAIL)
OSR_NEED("glibc", ">=", "2.35", NEED_FAIL)
OSR_RELEASE(dbdelve, "DBDelve", "ShayanAbbas1/dbdelve", "dbdelve-deps",
            "dbdelve-{version}-linux-{arch}.tar.gz",
            "dbdelve-{version}-windows-x86_64-setup.exe", RELEASE_SCRIPT)
OSR_PACKAGES(dbdelve, "Installing DBDelve", "dbdelve")
