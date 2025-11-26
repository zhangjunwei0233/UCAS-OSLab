#include <csr.h>
#include <os/lock_internal.h>
#include <os/loader.h>
#include <os/mm.h>
#include <os/sched.h>
#include <os/sched_internal.h>
#include <os/smp.h>
#include <os/string.h>
#include <os/task.h>
#include <printk.h>

#define EXEC_MAX_ARGC 16

static ptr_t setup_user_stack(ptr_t user_stack_top, int argc, char *argv[],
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
        *out_a0 = 0;
        *out_a1 = sp;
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
        memcpy((uint8_t *)sp, (const uint8_t *)arg, len);
        argv_user[i] = sp;
    }

    sp -= sizeof(reg_t);
    *(reg_t *)sp = 0;
    for (int i = argc - 1; i >= 0; --i) {
        sp -= sizeof(reg_t);
        *(reg_t *)sp = argv_user[i];
    }

    *out_a0 = argc;
    *out_a1 = sp;

    sp = ROUNDDOWN(sp, 16);

    return sp;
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

    pcb_t *new_task = sched_alloc_pcb();
    if (new_task == NULL) {
        return -1;
    }

    ptr_t entry = load_task_img(name);
    if (entry == 0) {
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    ptr_t kernel_stack_base = allocKernelPage(1);
    ptr_t user_stack_base = allocUserPage(1);

    if (kernel_stack_base == 0 || user_stack_base == 0) {
        if (kernel_stack_base != 0) {
            freeKernelPage(kernel_stack_base, 1);
        }
        if (user_stack_base != 0) {
            freeUserPage(user_stack_base, 1);
        }
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;
    ptr_t user_stack_top = user_stack_base + PAGE_SIZE;

    new_task->kernel_stack_base = kernel_stack_base;
    new_task->user_stack_base = user_stack_base;
    new_task->pid = process_id++;
    new_task->status = TASK_READY;
    new_task->cursor_x = 0;
    new_task->cursor_y = 0;
    new_task->wakeup_time = 0;
    uint64_t inherit_mask = current_running->affinity_mask;
    if (inherit_mask == 0) {
        inherit_mask = sched_all_cpu_mask();
    }
    new_task->affinity_mask = inherit_mask;
    new_task->last_hart = NR_CPUS;

    reg_t arg0 = 0, arg1 = 0;
    ptr_t user_init_sp = setup_user_stack(user_stack_top, argc, argv,
                                          &arg0, &arg1);
    if (user_init_sp == 0 && argc > 0) {
        sched_release_task_stack(new_task);
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    init_pcb_stack(kernel_stack_top, user_init_sp, entry, new_task,
                   arg0, arg1, 0, 0);

    list_add_tail(&new_task->list, &ready_queue);
    return new_task->pid;
}

pid_t do_thread_create(ptr_t entry_point, ptr_t arg)
{
    if (entry_point == 0) {
        return -1;
    }

    pcb_t *new_task = sched_alloc_pcb();
    if (new_task == NULL) {
        return -1;
    }

    ptr_t kernel_stack_base = allocKernelPage(1);
    ptr_t user_stack_base = allocUserPage(1);

    if (kernel_stack_base == 0 || user_stack_base == 0) {
        if (kernel_stack_base != 0) {
            freeKernelPage(kernel_stack_base, 1);
        }
        if (user_stack_base != 0) {
            freeUserPage(user_stack_base, 1);
        }
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;
    ptr_t user_stack_top = user_stack_base + PAGE_SIZE;

    new_task->kernel_stack_base = kernel_stack_base;
    new_task->user_stack_base = user_stack_base;
    new_task->pid = process_id++;
    new_task->status = TASK_READY;
    new_task->cursor_x = 0;
    new_task->cursor_y = 0;
    new_task->wakeup_time = 0;
    uint64_t mask = current_running->affinity_mask;
    if (mask == 0) {
        mask = sched_all_cpu_mask();
    }
    new_task->affinity_mask = mask;
    new_task->last_hart = NR_CPUS;

    init_pcb_stack(kernel_stack_top, user_stack_top, entry_point, new_task,
                   (reg_t)arg, 0, 0, 0);
    list_add_tail(&new_task->list, &ready_queue);
    return new_task->pid;
}

void do_exit(void)
{
    if (sched_is_idle_task(current_running)) {
        return;
    }

    sched_terminate_task(current_running);
    do_scheduler();
}

int do_kill(pid_t pid)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target)) {
        return -1;
    }

    if (target->status == TASK_EXITED || target->status == TASK_KILLED) {
        return 0;
    }

    if (target->status == TASK_BLOCKED) {
        lock_detach_blocked_task(target);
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

    pcb_t *target = sched_find_pcb(pid);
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

        const char *status_str;
        switch (pcb[i].status) {
        case TASK_BLOCKED:
            status_str = "BLOCKED";
            break;
        case TASK_RUNNING:
            status_str = "RUNNING";
            break;
        case TASK_READY:
            status_str = "READY";
            break;
        case TASK_KILLED:
            status_str = "KILLED";
            break;
        default:
            status_str = "UNKNOWN";
            break;
        }

        uint64_t mask = pcb[i].affinity_mask;
        int is_running = (pcb[i].status == TASK_RUNNING &&
                          pcb[i].last_hart < NR_CPUS);
        if (is_running) {
            printk("[%d] PID : %d\tSTATUS : %s\tmask: 0x%lx Running on core %lu\n",
                   i, pcb[i].pid, status_str, mask, pcb[i].last_hart);
        } else {
            printk("[%d] PID : %d\tSTATUS : %s\tmask: 0x%lx\n",
                   i, pcb[i].pid, status_str, mask);
        }
    }
}

pid_t do_getpid(void)
{
    return current_running->pid;
}

int do_set_affinity(pid_t pid, uint64_t mask)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target) ||
        target->status == TASK_EXITED) {
        return -1;
    }

    uint64_t filtered = sched_filter_mask(mask);
    if (filtered == 0) {
        return -1;
    }

    target->affinity_mask = filtered;

    if (target == current_running) {
        uint64_t hart_bit = sched_cpu_bit(get_current_cpu_id());
        if (hart_bit != 0 && (filtered & hart_bit) == 0) {
            do_scheduler();
        }
    }

    return 0;
}

long do_get_affinity(pid_t pid)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target) ||
        target->status == TASK_EXITED) {
        return -1;
    }

    return (long)target->affinity_mask;
}

int do_thread_join(pid_t tid)
{
    return do_waitpid(tid);
}

void do_thread_exit(void)
{
    do_exit();
}
