#ifndef _LINUX_STOP_MACHINE_H
#define _LINUX_STOP_MACHINE_H
/*
 * intel_ggtt.c uses stop_machine() only for the GUC top-reserve path, which is
 * out of scope for the Gen7 render port. The stub records the dependency and
 * returns an error so a stray call is loud instead of silently wrong.
 */
#include "../linuxcompat.h"
static inline int stop_machine(void (*fn)(void *), void *data, void *cpus)
{
    (void)fn; (void)data; (void)cpus;
    kprintf("[linuxcompat] stop_machine(): not supported for Gen7 port\n");
    return -ENOTSUPP;
}
#endif
