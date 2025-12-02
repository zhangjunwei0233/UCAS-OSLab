#ifndef OS_SCHED_INTERNAL_H_
#define OS_SCHED_INTERNAL_H_

#include <os/sched.h>

int sched_is_idle_task(pcb_t *task);
pcb_t *sched_find_pcb(pid_t pid);

void sched_activate_satp(pcb_t *task);
void sched_terminate_task(pcb_t *task);

uint64_t sched_all_cpu_mask(void);
uint64_t sched_cpu_bit(uint64_t hart);

#endif /* OS_SCHED_INTERNAL_H_ */
