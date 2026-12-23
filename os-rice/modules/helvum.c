/* modules/helvum.c -- Helvum PipeWire patchbay (GTK). Native, no config. An
 * available module: qpwgraph is the default patchbay in this rice.
 *
 * C89.
 */
#include "../lib/module.h"

OSR_MODULE("helvum", helvum, OSR_POSIX, NOT_THEMABLE)
OSR_PACKAGES(helvum, "Installing Helvum", "helvum")
