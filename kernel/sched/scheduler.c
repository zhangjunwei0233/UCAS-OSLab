#include <os/assert_utils.h>

#include <os/sched.h>
#include <os/smp.h>
#include <os/time.h>

#include "sched_internal.h"

static pcb_t *sched_idle_of(uint64_t hart)
{
    KERNEL_ASSERT(NR_CPUS > 0);
    if (hart >= NR_CPUS) {
        KERNEL_ASSERT_MSG(hart < NR_CPUS, "hart id exceeds NR_CPUS");
        hart = 0;
    }
    return &pid0_pcb[hart];
}

int sched_is_idle_task(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task passed into sched_is_idle_task");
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
        KERNEL_ASSERT_MSG(pid > 0, "sched_find_pcb expects positive pid");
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

void do_scheduler(void)
{
    KERNEL_ASSERT(current_running != NULL);
    check_sleeping();

    pcb_t *prev = current_running;
    uint64_t hart_id = get_current_cpu_id();
    uint64_t hart_bit = sched_cpu_bit(hart_id);
    pcb_t *idle = sched_idle_of(hart_id);
    pcb_t *next = NULL;

    KERNEL_ASSERT(prev != NULL);
    KERNEL_ASSERT(idle != NULL);

    if (prev->pending_kill == 1 && !sched_is_idle_task(prev)) {
        sched_terminate_task(prev);
    } else if (prev->status == TASK_RUNNING && !sched_is_idle_task(prev)) {
        prev->status = TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }

    list_node_t *iter = ready_queue.next;
    KERNEL_ASSERT(iter != NULL);
    while (iter != &ready_queue) {
        list_node_t *iter_next = iter->next;
        pcb_t *task = list_entry(iter, pcb_t, list);
        KERNEL_ASSERT(task != NULL);

        if (!sched_is_idle_task(task) && task->pending_kill == 1) {
            list_del(iter);
            sched_terminate_task(task);
            KERNEL_ASSERT(iter_next != NULL);
            iter = iter_next;
            continue;
        }

        if (hart_bit == 0 || (task->affinity_mask & hart_bit)) {
            list_del(iter);
            next = task;
            break;
        }

        iter = iter_next;
    }

    if (next == NULL) {
        next = idle;
    }

    KERNEL_ASSERT(next != NULL);
    current_running = next;
    next->status = TASK_RUNNING;
    next->last_hart = hart_id;

    sched_activate_satp(next);

    if (next == prev) {
        KERNEL_ASSERT(next == current_running);
        return;
    }
    switch_to(prev, next);
}

void do_sleep(uint32_t sleep_time)
{
    KERNEL_ASSERT(current_running != NULL);
    uint64_t now = get_ticks();
    uint64_t interval = (uint64_t)sleep_time * get_time_base();

    current_running->wakeup_time = now + interval;
    do_block(&current_running->list, &sleep_queue);
    do_scheduler();
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    KERNEL_ASSERT(pcb_node != NULL);
    KERNEL_ASSERT(queue != NULL);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    KERNEL_ASSERT(pcb != NULL);
    pcb->status = TASK_BLOCKED;
    list_del(pcb_node);
    list_add_tail(pcb_node, queue);
}

void do_unblock(list_node_t *pcb_node)
{
    KERNEL_ASSERT(pcb_node != NULL);
    list_del(pcb_node);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    KERNEL_ASSERT(pcb != NULL);
    pcb->status = TASK_READY;
    list_add_tail(pcb_node, &ready_queue);
}
