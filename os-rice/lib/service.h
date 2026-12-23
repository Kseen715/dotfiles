/* lib/service.h -- universal, idempotent service control (§8).
 *
 * Two verbs work on any init, so no module calls systemctl directly. The
 * init is OSR_INIT, detected once; the current state is checked before
 * acting, which is what makes a rerun a no-op.
 *
 * C89 + POSIX, and C89 + Win32.
 */
#ifndef OSR_SERVICE_H
#define OSR_SERVICE_H

#include "common.h"

/* osr_service_resolve -- the logical name mapped to the real service name
 * here, appended to out: the first row in lib/servicemap/<init>.map, then
 * <package manager>.map, then any.map (as pkgmap reads <manager>.map before
 * any.map, §1a), so one name covers units named differently per init and per
 * distro. An unlisted name is its own. */
void osr_service_resolve(Str *out, const char *name);

/* osr_service_enable -- enable the service and start it now, unless it
 * already is (declared in module.h too). Returns 1 on success; an unknown
 * init or a runit package shipping no service warns and returns 1. */
int osr_service_enable(const char *name);

/* osr_service_disable -- stop the service and disable it, unless it already
 * is. Returns 1 on success, including when there was nothing to disable. */
int osr_service_disable(const char *name);

#endif /* OSR_SERVICE_H */
