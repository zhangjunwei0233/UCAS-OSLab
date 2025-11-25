#ifndef KERNEL_LOCKING_LOCK_MODULE_H_
#define KERNEL_LOCKING_LOCK_MODULE_H_

#include <os/sched.h>

int mutex_detach_blocked(pcb_t *task);

int barrier_detach_blocked(pcb_t *task);

int condition_detach_blocked(pcb_t *task);

int semaphore_detach_blocked(pcb_t *task);
void semaphore_release_dead_owner(pcb_t *task);

int mailbox_detach_blocked(pcb_t *task, int is_send);
void mailbox_release_dead_owner(pcb_t *task);

#endif /* KERNEL_LOCKING_LOCK_MODULE_H_ */
