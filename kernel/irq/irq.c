#include "sys/syscall.h"
#include <os/irq.h>
#include <os/time.h>
#include <os/sched.h>
#include <os/kernel.h>
#include <printk.h>
#include <assert.h>
#include <csr.h>

handler_t irq_table[IRQC_COUNT];
handler_t exc_table[EXCC_COUNT];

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
    exc_table[EXCC_INST_PAGE_FAULT]  = handle_other;
    exc_table[EXCC_LOAD_PAGE_FAULT]  = handle_other;
    exc_table[EXCC_STORE_PAGE_FAULT] = handle_other;


    /* [p2-task4] initialize irq_table */
    /* NOTE: handle_int, handle_other, etc.*/
    irq_table[IRQC_U_SOFT]  = handle_other;
    irq_table[IRQC_S_SOFT]  = handle_irq_soft;
    irq_table[IRQC_M_SOFT]  = handle_other;
    irq_table[IRQC_U_TIMER] = handle_other;
    irq_table[IRQC_S_TIMER] = handle_irq_timer;
    irq_table[IRQC_M_TIMER] = handle_other;
    irq_table[IRQC_U_EXT]   = handle_other;
    irq_table[IRQC_S_EXT]   = handle_other;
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

void handle_irq_timer(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // [p2-task4] clock interrupt handler.
    // Note: use bios_set_timer to reset the timer and remember to reschedule
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    do_scheduler();
}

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
    assert(0);
}
