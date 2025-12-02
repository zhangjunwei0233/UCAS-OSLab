#include <os/list.h>
#include <os/sched.h>
#include <os/sched_internal.h>
#include <os/smp.h>
#include <os/time.h>

void do_scheduler(void)
{
    check_sleeping();

    pcb_t *prev = current_running;
    uint64_t hart_id = get_current_cpu_id();
    uint64_t hart_bit = sched_cpu_bit(hart_id);
    pcb_t *idle = sched_idle_of(hart_id);
    pcb_t *next = NULL;

    if (prev->status == TASK_KILLED && !sched_is_idle_task(prev)) {
        sched_terminate_task(prev);
    } else if (prev->status == TASK_RUNNING && !sched_is_idle_task(prev)) {
        prev->status = TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }

    list_node_t *iter = ready_queue.next;
    while (iter != &ready_queue) {
        list_node_t *iter_next = iter->next;
        pcb_t *task = list_entry(iter, pcb_t, list);

        if (!sched_is_idle_task(task) && task->status == TASK_KILLED) {
            list_del(iter);
            sched_terminate_task(task);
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

    current_running = next;
    next->status = TASK_RUNNING;
    next->last_hart = hart_id;

    sched_activate_satp(next);

    if (next == prev) {
        return;
    }
    switch_to(prev, next);
}

void do_sleep(uint32_t sleep_time)
{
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
    list_del(pcb_node);
    list_add_tail(pcb_node, queue);
}

void do_unblock(list_node_t *pcb_node)
{
    list_del(pcb_node);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_READY;
    list_add_tail(pcb_node, &ready_queue);
}
