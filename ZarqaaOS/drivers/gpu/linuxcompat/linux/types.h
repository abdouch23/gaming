#ifndef _LINUX_TYPES_H
#define _LINUX_TYPES_H
/* Re-export the Linux shims under the canonical <linux/types.h> path so the
 * verbatim i915 sources resolve with `-I drivers/gpu/linuxcompat`. */
#include "../linuxcompat.h"
#endif
