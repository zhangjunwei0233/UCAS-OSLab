#ifndef SMP_H
#define SMP_H

#include <type.h>

#define NR_CPUS 2
extern void smp_init();
extern void wakeup_other_hart();
extern uint64_t get_current_cpu_id();
extern void lock_kernel();
extern void unlock_kernel();
extern void smp_mark_online(uint64_t hart);
/* Poke other harts (via SSIP) to flush their TLB entries after a swap event. */
extern void smp_ipi_handle(void);
extern void smp_tlb_broadcast(uintptr_t va);

#endif /* SMP_H */
