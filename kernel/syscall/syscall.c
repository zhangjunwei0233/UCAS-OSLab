#include "asm/regs.h"
#include "printk.h"
#include "type.h"
#include <sys/syscall.h>

long (*syscall[NUM_SYSCALLS])();

void handle_syscall(regs_context_t *regs, uint64_t interrupt, uint64_t cause)
{
    /* TODO: [p2-task3] handle syscall exception */
    /**
     * HINT: call syscall function like syscall[fn](arg0, arg1, arg2),
     * and pay attention to the return value and sepc
     */
    uint64_t sysno = regs->regs[OFFSET_REG_A7 / sizeof(reg_t)];

    if (sysno >= NUM_SYSCALLS || syscall[sysno] == NULL) {
        printk("[SYS] Unknown syscall: %lu\n", sysno);
        regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = -1;
        regs->sepc += 4;
        return;
    }

    long ret = syscall[sysno](
        regs->regs[OFFSET_REG_A0 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A1 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A2 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A3 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A4 / sizeof(reg_t)]
    );

    regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = ret;
    regs->sepc += 4;
}
