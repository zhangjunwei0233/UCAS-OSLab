#include <asm/regs.h>
#include <csr.h>
#include <os/list.h>
#include <os/lock.h>
#include <os/loader.h>
#include <os/mm.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/task.h>
#include <os/time.h>
#include <os/smp.h>
#include <printk.h>
#include <screen.h>

pcb_t pcb[NUM_MAX_TASK];
ptr_t pid0_stack[NR_CPUS];
pcb_t pid0_pcb[NR_CPUS];

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;

static pcb_t *__find_pcb(pid_t pid);
static void __release_waiters(pcb_t *task);
static pcb_t *__alloc_free_pcb(void);
static void __release_task_stack(pcb_t *task);
static void __terminate_task(pcb_t *task);
extern void ret_from_exception(void);
static inline pcb_t *__idle_of(uint64_t hart)
{
    if (hart >= NR_CPUS) {
        hart = 0;
    }
    return &pid0_pcb[hart];
}

static inline int __is_idle_task(pcb_t *task)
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

#define EXEC_MAX_ARGC 16
static ptr_t __setup_user_stack(ptr_t user_stack_top, int argc, char *argv[],
                              reg_t *out_a0, reg_t *out_a1);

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

void do_scheduler(void)
{
    // [p2-task3] Check sleep queue to wake up PCBs
    check_sleeping();

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    /* Scheduler flow:
     *   1. Clean up the previously running task (if it was killed) or
     *      requeue it when it is still runnable.
     *   2. Pull the next candidate from the ready queue (falling back to
     *      pid0 when idle) and discard any killed entries encountered.
     *   3. Mark the selected task RUNNING and context-switch if it differs
     *      from the current one.
     * This deferred kill handling guarantees that tasks sleeping on other
     * cores are reclaimed only when the scheduler safely owns them. */
    pcb_t *prev = current_running;
    uint64_t hart_id = get_current_cpu_id();
    pcb_t *idle = __idle_of(hart_id);
    pcb_t *next;

    // handle previous running task
    if (prev->status == TASK_KILLED && !__is_idle_task(prev)) {
        __terminate_task(prev);
    } else if (prev->status == TASK_RUNNING && !__is_idle_task(prev)) {
        prev->status = TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }

    // Select next running
    while (1) {
        if (list_empty(&ready_queue)) {
            next = idle;
        } else {
            list_node_t *node = ready_queue.next;
            list_del(node);
            next = list_entry(node, pcb_t, list);
        }

        if (!__is_idle_task(next) && next->status == TASK_KILLED) {
            __terminate_task(next);
            continue;
        }

        break;
    }

    current_running = next;
    next->status = TASK_RUNNING;

    if (next == prev) {
        return;
    }

    switch_to(prev, next);
}

void do_sleep(uint32_t sleep_time)
{
    // you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    // 2. set the wake up time for the blocked task
    // 3. reschedule because the current_running is blocked.
    uint64_t now = get_ticks();
    uint64_t interval = (uint64_t)sleep_time * get_time_base();

    current_running->wakeup_time = now + interval;
    do_block(&current_running->list, &sleep_queue);
    do_scheduler();
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_BLOCKED;
    /* detach from whatever queue it currently links to */
    list_del(pcb_node);
    /* queue the task on the specified wait queue */
    list_add_tail(pcb_node, queue);
}

void do_unblock(list_node_t *pcb_node)
{
    list_del(pcb_node);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_READY;
    /* place the task back on the ready queue for scheduling */
    list_add_tail(pcb_node, &ready_queue);
}

pid_t do_exec(char *name, int argc, char *argv[])
{
    if (name == NULL) {
        return -1;
    }

    if (argc < 0) {
        argc = 0;
    }

    if (argc > EXEC_MAX_ARGC) {
        return -1;
    }

    // Load program
    ptr_t entry = load_task_img(name);
    if (entry == 0) {
        return -1;
    }

    // Prepare resources
    // PCB block
    pcb_t *new_task = __alloc_free_pcb();
    if (new_task == NULL) {
        return -1;
    }
    // Stacks
    ptr_t kernel_stack_base = allocKernelPage(1);
    ptr_t user_stack_base = allocUserPage(1);
    ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;
    ptr_t user_stack_top = user_stack_base + PAGE_SIZE;

    new_task->kernel_stack_base = kernel_stack_base;
    new_task->user_stack_base = user_stack_base;
    new_task->pid = process_id++;
    new_task->status = TASK_READY;
    new_task->cursor_x = 0;
    new_task->cursor_y = 0;
    new_task->wakeup_time = 0;

    // Prepare user stack (pass arguments to user main function)
    reg_t arg0 = 0, arg1 = 0;  // stores argc and argv
    ptr_t user_init_sp = __setup_user_stack(user_stack_top, argc, argv,
                                            &arg0, &arg1);
    if (user_init_sp == 0 && argc > 0) {
        __release_task_stack(new_task);
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    // Initialize user/kernel stack (prepare fake context for thread resume)
    init_pcb_stack(kernel_stack_top, user_init_sp, entry, new_task,
                   arg0, arg1, 0, 0);
    // Insert to ready queue
    list_add_tail(&new_task->list, &ready_queue);
    return new_task->pid;
}

void do_exit(void)
{
    if (__is_idle_task(current_running)) {
        return;
    }

    __terminate_task(current_running);
    do_scheduler();
}

int do_kill(pid_t pid)
{
    pcb_t *target = __find_pcb(pid);
    if (target == NULL || __is_idle_task(target)) {
        return -1;
    }

    if (target->status == TASK_EXITED || target->status == TASK_KILLED) {
        return 0;
    }

    // If a blocked task gets killed, insert it to ready_queue first
    if (target->status == TASK_BLOCKED) {
        list_del(&target->list);
        list_add_tail(&target->list, &ready_queue);
    }

    target->status = TASK_KILLED;
    return 0;
}

int do_waitpid(pid_t pid)
{
    if (pid <= 0) {
        return -1;
    }

    pcb_t *target = __find_pcb(pid);
    if (target == NULL || target == current_running) {
        return -1;
    }

    if (target->status == TASK_EXITED) {
        return pid;
    }

    do_block(&current_running->list, &target->wait_list);
    do_scheduler();
    return pid;
}

void do_process_show(void)
{
    printk("[Process Table]:\n");

    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0 || pcb[i].status == TASK_EXITED) {
            continue;
        }

        const char *status_str = "UNKNOWN";
        switch (pcb[i].status) {
            case TASK_RUNNING:
                status_str = "RUNNING";
                break;
            case TASK_READY:
                status_str = "READY";
                break;
            case TASK_BLOCKED:
                status_str = "BLOCKED";
                break;
            case TASK_KILLED:
                status_str = "KILLED";
                break;
            default:
                status_str = "EXITED";
                break;
        }

        printk("[%d] PID : %d\tSTATUS : %s\n", i, pcb[i].pid, status_str);
    }
}

pid_t do_getpid(void)
{
    return current_running->pid;
}

static pcb_t *__alloc_free_pcb(void)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0 || pcb[i].status == TASK_EXITED) {
            pcb_t *slot = &pcb[i];
            memset(slot, 0, sizeof(pcb_t));
            list_init(&slot->list);
            list_init(&slot->wait_list);
            return slot;
        }
    }
    return NULL;
}

static pcb_t *__find_pcb(pid_t pid)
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

static void __release_waiters(pcb_t *task)
{
    while (!list_empty(&task->wait_list)) {
        list_node_t *node = task->wait_list.next;
        do_unblock(node);
    }
}

static void __release_task_stack(pcb_t *task)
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

static void __terminate_task(pcb_t *task)
{
    if (task == NULL || __is_idle_task(task)) {
        return;
    }

    task->status = TASK_EXITED;
    do_mutex_release_owner(task->pid);
    __release_task_stack(task);
    __release_waiters(task);
}

static ptr_t __setup_user_stack(ptr_t user_stack_top, int argc, char *argv[],
                              reg_t *out_a0, reg_t *out_a1)
{
    ptr_t sp = user_stack_top;
    reg_t argv_user[EXEC_MAX_ARGC];

    for (int i = 0; i < EXEC_MAX_ARGC; ++i) {
        argv_user[i] = 0;
    }

    if (argc == 0) {
        sp = ROUNDDOWN(sp, 16);
        sp -= sizeof(reg_t);
        *(reg_t *)sp = 0;
        *out_a0 = 0;  // argc
        *out_a1 = sp;  // argv
        return sp;
    }

    if (argv == NULL) {
        return 0;
    }

    for (int i = argc - 1; i >= 0; --i) {
        char *arg = argv[i];
        if (arg == NULL) {
            return 0;
        }

        size_t len = strlen(arg) + 1;
        sp -= len;
        memcpy((uint8_t *)sp, (const uint8_t *)arg, len);  // copy arg str to user stack
        argv_user[i] = sp;
    }

    sp = ROUNDDOWN(sp, 16);

    sp -= sizeof(reg_t);
    *(reg_t *)sp = 0;  // NULL terminator for argv[] list on user stack
    for (int i = argc - 1; i >= 0; --i) {
        sp -= sizeof(reg_t);
        *(reg_t *)sp = argv_user[i];  // push argv[] to stack
    }

    *out_a0 = argc;  // argc
    *out_a1 = sp;  // argv
    return sp;
}
