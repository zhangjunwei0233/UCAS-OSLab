#include <os/assert_utils.h>
#include <os/kernel.h>
#include <os/mm.h>
#include <os/sched.h>
#include <os/smp.h>
#include <printk.h>
#include <pgtable.h>

#include "smp_internal.h"

static volatile int cpu_online[NR_CPUS];
static volatile unsigned long cpu_online_mask;

/*
 * When one hart evicts or rehydrates a page (e.g. swap_out/swap_in),
 * every other hart that still has the old mapping cached must flush its TLB.
 * We implement a tiny per-hart command mailbox that the swapper fills before
 * sending a software IPI.  Each entry records the VA to flush (or -1 for full
 * TLB) plus a pending bit so the receiver knows a shootdown is waiting.
 */
typedef struct {
    volatile uintptr_t va;
    volatile int flush_all;
    volatile int pending;
} tlb_cmd_t;

static tlb_cmd_t tlb_cmds[NR_CPUS];

void smp_init(void)
{
    KERNEL_ASSERT(NR_CPUS > 0);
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
        KERNEL_ASSERT_MSG(hart < NR_CPUS, "smp_mark_online invalid hart id");
        return;
    }
    cpu_online[hart] = 1;
    cpu_online_mask |= (1UL << hart);
    asm volatile("fence rw, rw" ::: "memory");
}

static inline void smp_install_tlb_cmd(int hart, uintptr_t va)
{
    if (hart >= NR_CPUS) {
        KERNEL_ASSERT_MSG(hart < NR_CPUS, "smp_install_tlb_cmd invalid hart id");
        return;
    }
    tlb_cmd_t *cmd = &tlb_cmds[hart];
    KERNEL_ASSERT(cmd != NULL);
    if (cmd->pending && cmd->va != (uintptr_t)(-1)) {
        cmd->va = (uintptr_t)(-1);
    } else if (!cmd->pending) {
        cmd->va = va;
    }
    cmd->pending = 1;
    asm volatile("fence w, w" ::: "memory");
}

void smp_tlb_broadcast(uintptr_t va)
{
    /*
     * Called from the swapper after it updates a PTE.  It records the pending
     * flush for every other online hart and raises SSIP so they can pick up
     * the command in their soft interrupt handler before returning to user
     * mode.  This keeps remote cores from executing with stale translations.
     */
    if (va != (uintptr_t)(-1)) {
        KERNEL_ASSERT((va & (PAGE_SIZE - 1)) == 0);
    }
    unsigned long targets = cpu_online_mask;
    uint64_t self = get_current_cpu_id();
    if (self < NR_CPUS) {
        targets &= ~(1UL << self);
    }
    if (targets == 0) {
        return;
    }
    for (int hart = 0; hart < NR_CPUS; ++hart) {
        if (!(targets & (1UL << hart))) {
            continue;
        }
        smp_install_tlb_cmd(hart, va);
    }
    send_ipi(&targets);
}

void smp_ipi_handle(void)
{
    /*
     * Runs on the target hart inside the software interrupt handler.
     * If a swapper queued a flush for us, perform the flush now so that
     * we can safely return to user space without referencing freed frames.
     */
    uint64_t hart = get_current_cpu_id();
    if (hart >= NR_CPUS) {
        KERNEL_ASSERT_MSG(hart < NR_CPUS, "smp_ipi_handle invalid hart id");
        return;
    }
    tlb_cmd_t *cmd = &tlb_cmds[hart];
    KERNEL_ASSERT(cmd != NULL);
    if (!cmd->pending) {
        return;
    }
    uintptr_t va = cmd->va;
    cmd->pending = 0;
    asm volatile("fence rw, rw" ::: "memory");
    if (va == (uintptr_t)(-1)) {
        local_flush_tlb_all();
    } else {
        local_flush_tlb_page(va);
    }
}
