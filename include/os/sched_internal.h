#ifndef OS_SCHED_INTERNAL_H_
#define OS_SCHED_INTERNAL_H_

#include <os/sched.h>

uint64_t sched_all_cpu_mask(void);
uint64_t sched_cpu_bit(uint64_t hart);
uint64_t sched_filter_mask(uint64_t mask);
pcb_t *sched_idle_of(uint64_t hart);
int sched_is_idle_task(pcb_t *task);
pcb_t *sched_find_pcb(pid_t pid);
pcb_t *sched_alloc_pcb(void);
void sched_terminate_task(pcb_t *task);
void sched_release_address_space(pcb_t *task);
void sched_activate_satp(pcb_t *task);
ptr_t sched_map_thread_stack(pcb_t *task);

#endif /* OS_SCHED_INTERNAL_H_ */
