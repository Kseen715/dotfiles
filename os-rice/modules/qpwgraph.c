/* modules/qpwgraph.c -- qpwgraph PipeWire patchbay. Native, no config.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("qpwgraph", qpwgraph, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(qpwgraph, "Installing qpwgraph", "qpwgraph")
