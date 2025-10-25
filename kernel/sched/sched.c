#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>

pcb_t pcb[NUM_MAX_TASK];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
pcb_t pid0_pcb;

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;
void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs
    check_sleeping();

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    // Pick next runnable task, defaulting to pid0 when idle.
    pcb_t *prev = current_running;
    pcb_t *next;

    if (list_empty(&ready_queue)) {
        next = &pid0_pcb;
    } else {
        list_node_t *node = ready_queue.next;
        list_del(node);
        next = list_entry(node, pcb_t, list);
    }

    // If there's nothing else to run, keep the current task (pid0) active.
    if (next == prev) {
        current_running = next;
        next->status = TASK_RUNNING;
        return;
    }

    // Requeue the previous task if it is still runnable.
    if (prev->status == TASK_RUNNING && prev != &pid0_pcb) {
        prev->status = TASK_READY;
        list_add_tail(&prev->list, &ready_queue);
    }

    // Update current_running
    next->status = TASK_RUNNING;
    current_running = next;

    switch_to(prev, next);
}

void do_sleep(uint32_t sleep_time)
{
    // TODO: [p2-task3] sleep(seconds)
    // NOTE: you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    // 2. set the wake up time for the blocked task
    // 3. reschedule because the current_running is blocked.
    uint64_t now = get_ticks();
    uint64_t interval = (uint64_t)sleep_time * get_time_base();

    current_running->wakeup_time = now + interval;
    do_block(&current_running->list, &sleep_queue);
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_BLOCKED;
    /* detach from whatever queue it currently links to */
    list_del(pcb_node);
    /* queue the task on the specified wait queue */
    list_add_tail(pcb_node, queue);
    /* pick a new runnable task */
    do_scheduler();
}

void do_unblock(list_node_t *pcb_node)
{
    list_del(pcb_node);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_READY;
    /* place the task back on the ready queue for scheduling */
    list_add_tail(pcb_node, &ready_queue);
}
