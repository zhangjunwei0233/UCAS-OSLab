/*
 * Internal locking helpers shared between the scheduler and the
 * synchronization primitives. Keep exposed prototypes minimal so the
 * public lock API stays lean.
 */

#ifndef OS_LOCK_INTERNAL_H_
#define OS_LOCK_INTERNAL_H_

#include <type.h>

struct pcb;

int lock_detach_blocked_task(struct pcb *task);
void lock_release_dead_owner(struct pcb *task);

#endif /* OS_LOCK_INTERNAL_H_ */
