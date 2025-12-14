#include "sys/syscall.h"
#include <os/irq.h>
#include <os/time.h>
#include <os/sched.h>
#include <os/mm.h>
#include <os/kernel.h>
#include <os/smp.h>
#include <printk.h>
#include <os/assert_utils.h>
#include <csr.h>
#include <os/debug_log.h>
#include <os/vm_manager.h>
#include <plic.h>
#include <os/net.h>

/*=========================================================================*/
// Global handlers
/*=========================================================================*/

handler_t irq_table[IRQC_COUNT];
handler_t exc_table[EXCC_COUNT];

static void handle_page_fault(regs_context_t *reg, uint64_t stval, uint64_t scause);
static void handle_irq_soft(regs_context_t *regs, uint64_t stval, uint64_t scause);

/*
 * init_exception - populate the exception/interrupt dispatch tables.
 * Each hart must still call setup_exception() later to program stvec and
 * enable the desired interrupt bits once its local context is ready.
 */
void init_exception()
{
    /* [p2-task3] initialize exc_table */
    /* NOTE: handle_syscall, handle_other, etc.*/
    exc_table[EXCC_INST_MISALIGNED]  = handle_other;
    exc_table[EXCC_INST_ACCESS]      = handle_other;
    exc_table[EXCC_BREAKPOINT]       = handle_other;
    exc_table[EXCC_LOAD_ACCESS]      = handle_other;
    exc_table[EXCC_STORE_ACCESS]     = handle_other;
    exc_table[EXCC_SYSCALL]          = handle_syscall;
    exc_table[EXCC_INST_PAGE_FAULT]  = handle_page_fault;
    exc_table[EXCC_LOAD_PAGE_FAULT]  = handle_page_fault;
    exc_table[EXCC_STORE_PAGE_FAULT] = handle_page_fault;


    /* [p2-task4] initialize irq_table */
    /* NOTE: handle_int, handle_other, etc.*/
    irq_table[IRQC_U_SOFT]  = handle_other;
    irq_table[IRQC_S_SOFT]  = handle_irq_soft;
    irq_table[IRQC_M_SOFT]  = handle_other;
    irq_table[IRQC_U_TIMER] = handle_other;
    irq_table[IRQC_S_TIMER] = handle_irq_timer;
    irq_table[IRQC_M_TIMER] = handle_other;
    irq_table[IRQC_U_EXT]   = handle_other;
    irq_table[IRQC_S_EXT]   = handle_irq_ext;
    irq_table[IRQC_M_EXT]   = handle_other;
}

void interrupt_helper(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // [p2-task3] & [p2-task4] interrupt handler.
    // call corresponding handler by the value of `scause`
    if (scause >> 63) {  // Interrupt
        irq_table[scause & 0x7fffffff](regs, stval, scause);
    } else {  // Exception
        exc_table[scause](regs, stval, scause);
    }
}

/*=========================================================================*/
// Timer irq handler
/*=========================================================================*/

void handle_irq_timer(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // [p2-task4] clock interrupt handler.
    // Note: use bios_set_timer to reset the timer and remember to reschedule
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    do_scheduler();

}

/*=========================================================================*/
// Soft irq handler
/*=========================================================================*/

static inline void clear_soft_pending(void)
{
    uint64_t mask = SIE_SSIE;
    asm volatile("csrc sip, %0" : : "r"(mask) : "memory");
}

static void handle_irq_soft(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    (void)regs;
    (void)stval;
    (void)scause;
    clear_soft_pending();
}

/*=========================================================================*/
// External irq handler
/*=========================================================================*/
void handle_irq_ext(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    DEBUG_LOG("irq", "received an external interrupt.");

    uint32_t hwirq = plic_claim();
    if (hwirq == 0) {
        return;
    }

    switch (hwirq) {
        case PLIC_E1000_QEMU_IRQ:
        case PLIC_E1000_PYNQ_IRQ:
            net_handle_irq();
            break;
        default:
            handle_other(regs, stval, scause);
            break;
    }

    plic_complete(hwirq);
}

/*=========================================================================*/
// Page Fault exc handler
/*=========================================================================*/

/* Check if a faulting VA is from user space */
static inline int page_fault_is_user_addr(uintptr_t addr)
{
    return (addr & ~VA_MASK) == 0;
}

/* If page fault handler fails, kill the process */
static void page_fault_kill(regs_context_t *regs, uintptr_t bad_va,
                            uint64_t scause, const char *reason)
{
    DEBUG_LOG("pf", "%s (va=0x%lx scause=0x%lx)\n", reason, bad_va, scause);
    if (current_running == NULL || current_running->pid == 0) {
        handle_other(regs, bad_va, scause);
        return;
    }
    current_running->pending_kill = 1;
    do_scheduler();
}

static void handle_page_fault(regs_context_t *reg, uint64_t stval, uint64_t scause)
{
    uintptr_t bad_va = stval;
    pcb_t *task = current_running;

    // Page Fault should Not occur in Kernel Space
    if (task == NULL || task->pid == 0) {
        page_fault_kill(reg, bad_va, scause, "kernel page fault");
        return;
    }

    // Page Fault should only come from User Space
    if (!page_fault_is_user_addr(bad_va)) {
        page_fault_kill(reg, bad_va, scause, "non-user address");
        return;
    }

    if (task->pgdir_pa == 0) {
        page_fault_kill(reg, bad_va, scause, "missing user pgdir");
        return;
    }

    uintptr_t pgdir = (uintptr_t)pa2kva(task->pgdir_pa);
    if (pgdir == 0) {
        page_fault_kill(reg, bad_va, scause, "invalid pgdir mapping");
        return;
    }

    PTE *pte = get_user_pte(pgdir, bad_va, 1);
    if (pte == NULL) {
        page_fault_kill(reg, bad_va, scause, "pte walk failed");
        return;
    }

    if (get_attribute(*pte, _PAGE_SOFT) &&
        !get_attribute(*pte, _PAGE_PRESENT)) {  // Page swapped out
        KERNEL_ASSERT(task->vm_space != NULL);
        if (vm_swap_in_page(task->vm_space, bad_va, pte) != 0) {
            page_fault_kill(reg, bad_va, scause, "swap-in failed");
            return;
        }
        return;
    }

    uintptr_t kva = alloc_page_helper(bad_va, pgdir); // Page not Allocated
    if (kva == 0) {
        page_fault_kill(reg, bad_va, scause, "alloc_page_helper failed");
        return;
    }

    uintptr_t flush_va = ROUNDDOWN(bad_va, PAGE_SIZE);
    local_flush_tlb_page(flush_va);
}

/*=========================================================================*/
// Default handler (panics)
/*=========================================================================*/

void handle_other(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    char* reg_name[] = {
        "zero "," ra  "," sp  "," gp  "," tp  ",
        " t0  "," t1  "," t2  ","s0/fp"," s1  ",
        " a0  "," a1  "," a2  "," a3  "," a4  ",
        " a5  "," a6  "," a7  "," s2  "," s3  ",
        " s4  "," s5  "," s6  "," s7  "," s8  ",
        " s9  "," s10 "," s11 "," t3  "," t4  ",
        " t5  "," t6  "
    };
    for (int i = 0; i < 32; i += 3) {
        for (int j = 0; j < 3 && i + j < 32; ++j) {
            printk("%s : %016lx ",reg_name[i+j], regs->regs[i+j]);
        }
        printk("\n\r");
    }
    printk("sstatus: 0x%lx sbadaddr: 0x%lx scause: %lu\n\r",
           regs->sstatus, regs->sbadaddr, regs->scause);
    printk("sepc: 0x%lx\n\r", regs->sepc);
    printk("tval: 0x%lx cause: 0x%lx\n", stval, scause);
    KERNEL_ASSERT_MSG(0, "unhandled exception/interrupt");
}
