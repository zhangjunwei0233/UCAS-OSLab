#include <os/kernel.h>
#include <os/sched.h>
#include <os/smp.h>
#include <printk.h>

#include "smp_internal.h"

static volatile int cpu_online[NR_CPUS];

void smp_init(void)
{
    smp_bkl_init();
}

void wakeup_other_hart(void)
{
    printk("> [SMP] Hart 0 started.\n");
    unsigned long mask = 0;
    uint64_t self = get_current_cpu_id();

    for (uint64_t hart = 0; hart < NR_CPUS; ++hart) {
        if (hart == self) {
            continue;
        }
        if (!cpu_online[hart]) {
            mask |= (1UL << hart);
        }
    }

    if (mask == 0) {
        return;
    }

    send_ipi(&mask);

    for (uint64_t hart = 0; hart < NR_CPUS; ++hart) {
        if (!(mask & (1UL << hart))) {
            continue;
        }
        while (!cpu_online[hart]) {
            ;
        }
        printk("> [SMP] Hart %lu started.\n", (unsigned long)hart);
    }
}

void smp_mark_online(uint64_t hart)
{
    if (hart >= NR_CPUS) {
        return;
    }
    cpu_online[hart] = 1;
    asm volatile("fence rw, rw" ::: "memory");
}
