#include <asm/regs.h>
#include <csr.h>
#include <os/lock_internal.h>
#include <os/mm.h>
#include <os/sched_internal.h>
#include <os/string.h>
#include <os/task.h>

pcb_t pcb[NUM_MAX_TASK];
ptr_t pid0_stack[NR_CPUS];
pcb_t pid0_pcb[NR_CPUS];

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

pid_t process_id = 1;

extern void ret_from_exception(void);

static void __release_waiters(pcb_t *task)
{
    while (!list_empty(&task->wait_list)) {
        list_node_t *node = task->wait_list.next;
        do_unblock(node);
    }
}

static uint64_t __all_cpu_mask_internal(void)
{
    if (NR_CPUS >= 64) {
        return ~0ULL;
    }
    return (1UL << NR_CPUS) - 1;
}

uint64_t sched_all_cpu_mask(void)
{
    return __all_cpu_mask_internal();
}

uint64_t sched_cpu_bit(uint64_t hart)
{
    if (hart >= 64) {
        return 0;
    }
    return (1UL << hart);
}

uint64_t sched_filter_mask(uint64_t mask)
{
    return mask & __all_cpu_mask_internal();
}

pcb_t *sched_idle_of(uint64_t hart)
{
    if (hart >= NR_CPUS) {
        hart = 0;
    }
    return &pid0_pcb[hart];
}

int sched_is_idle_task(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }
    for (int i = 0; i < NR_CPUS; ++i) {
        if (task == &pid0_pcb[i]) {
            return 1;
        }
    }
    return 0;
}

pcb_t *sched_find_pcb(pid_t pid)
{
    if (pid <= 0) {
        return NULL;
    }

    if (pid == 0) {
        return &pid0_pcb[0];
    }

    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == pid) {
            return &pcb[i];
        }
    }

    return NULL;
}

pcb_t *sched_alloc_pcb(void)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0 || pcb[i].status == TASK_EXITED) {
            pcb_t *slot = &pcb[i];
            memset(slot, 0, sizeof(pcb_t));
            list_init(&slot->list);
            list_init(&slot->wait_list);
            slot->last_hart = NR_CPUS;
            return slot;
        }
    }
    return NULL;
}

void sched_release_task_stack(pcb_t *task)
{
    if (task == NULL) {
        return;
    }
    if (task->kernel_stack_base != 0) {
        freeKernelPage(task->kernel_stack_base, 1);
        task->kernel_stack_base = 0;
    }
    if (task->user_stack_base != 0) {
        freeUserPage(task->user_stack_base, 1);
        task->user_stack_base = 0;
    }
}

void sched_terminate_task(pcb_t *task)
{
    if (task == NULL || sched_is_idle_task(task)) {
        return;
    }

    task->status = TASK_EXITED;
    lock_release_dead_owner(task);
    sched_release_task_stack(task);
    __release_waiters(task);
}

void init_pcb_stack(ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
                    pcb_t *task, reg_t arg0, reg_t arg1, reg_t arg2, reg_t arg3)
{
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    memset(pt_regs, 0, sizeof(regs_context_t));
    pt_regs->sepc = (reg_t)entry_point;
    pt_regs->sstatus = (reg_t)SR_SPIE;
    pt_regs->regs[OFFSET_REG_RA / sizeof(reg_t)] = (reg_t)entry_point;
    pt_regs->regs[OFFSET_REG_SP / sizeof(reg_t)] = (reg_t)user_stack;
    pt_regs->regs[OFFSET_REG_TP / sizeof(reg_t)] = (reg_t)task;
    pt_regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = arg0;
    pt_regs->regs[OFFSET_REG_A1 / sizeof(reg_t)] = arg1;
    pt_regs->regs[OFFSET_REG_A2 / sizeof(reg_t)] = arg2;
    pt_regs->regs[OFFSET_REG_A3 / sizeof(reg_t)] = arg3;

    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));

    memset(pt_switchto, 0, sizeof(switchto_context_t));
    pt_switchto->regs[SWITCH_TO_RA / sizeof(reg_t)] = (reg_t)ret_from_exception;
    pt_switchto->regs[SWITCH_TO_SP / sizeof(reg_t)] = (reg_t)pt_regs;

    task->kernel_sp = (reg_t)pt_switchto;
    task->user_sp = user_stack;
}
