#include "type.h"
#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>

#define SCHED_RUNTIME_MAX        (TIMER_INTERVAL * 4ULL)   /* cap measured runtime per slice */
#define SCHED_SCALED_DELTA_MAX   (TIMER_INTERVAL * 32ULL)  /* cap penalty after scaling */
#define SCHED_WORKLOAD_BASE      4                         /* baseline scaling divisor */
#define SCHED_WORKLOAD_MAX_GAP   64                        /* max workload difference */
#define SCHED_WORKLOAD_MAX_VALUE 1024                      /* clamp untrusted reports */

/* Lightweight clamp helper (GNU statement-expr) to keep range logic tidy */
#define CLAMP(val, lo, hi) ({                         \
        __typeof__(val) __v = (val);                  \
        __typeof__(lo) __lo = (lo);                   \
        __typeof__(hi) __hi = (hi);                   \
        __v < __lo ? __lo : (__v > __hi ? __hi : __v);\
    })

pcb_t pcb[NUM_MAX_TASK];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
pcb_t pid0_pcb;

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;

/* Small helpers ---------------------------------------------------------- */

/* Insert task into ready queue ordered by vruntime */
static inline void ready_queue_insert(pcb_t *task)
{
    list_del(&task->list);

    list_node_t *pos = ready_queue.next;
    while (pos != &ready_queue) {
        pcb_t *cur = list_entry(pos, pcb_t, list);
        if (task->vruntime < cur->vruntime) {
            __list_add(&task->list, pos->prev, pos);
            return;
        }
        pos = pos->next;
    }

    list_add_tail(&task->list, &ready_queue);
}

/* Observe current maximum workload so we know who is lagging behind */
static inline int scheduler_max_workload(void)
{
    assertm(pid0_pcb.workload == -1, "pid0's workload is not -1");

    int max = -1;

    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0) {
            continue;
        }
        if (pcb[i].workload < 0 || pcb[i].status == TASK_EXITED) {
            continue;
        }

        if (pcb[i].workload > max) {
            max = pcb[i].workload;
        }
    }

    return max;
}

/* Scale runtime according to reported remaining workload */
static inline uint64_t scheduler_scale_delta(pcb_t *task, uint64_t delta, int max_workload)
{
    if (delta == 0 || task == &pid0_pcb) {
        return 0;
    }

    if (task->workload < 0 || max_workload < 0) {
        return CLAMP(delta, 0ULL, SCHED_RUNTIME_MAX);
    }

    delta = CLAMP(delta, 0ULL, SCHED_RUNTIME_MAX);

    int gap = CLAMP(max_workload - task->workload, 0, SCHED_WORKLOAD_MAX_GAP);

    uint64_t scaled = delta * (SCHED_WORKLOAD_BASE + (uint64_t)gap);
    scaled /= SCHED_WORKLOAD_BASE;
    scaled = CLAMP(scaled, 0ULL, SCHED_SCALED_DELTA_MAX);

    return scaled;
}

static inline void vruntime_count_start(pcb_t *task)
{
    if (task == &pid0_pcb) {
        return;
    }
    assertm(task != NULL, "Invalid task pointer");

    uint64_t now = get_ticks();
    task->last_sched_time = now;
}

static inline uint64_t vruntime_count_end(pcb_t *task)
{
    if (task == &pid0_pcb) {
        return 0;
    }
    assertm(task != NULL, "Invalid task pointer");

    int max_workload = scheduler_max_workload();

    uint64_t delta = 0;
    uint64_t now = get_ticks();
    uint64_t last = task->last_sched_time;

    // Compute real runtime delta
    assertm(last != 0, "Task has zero last_sched_time");
    delta = now - last;
    assertm(delta >= 0, "Task ran for a negative period of time");

    // Convert to vruntime delta
    uint64_t scaled = scheduler_scale_delta(task, delta, max_workload);

    // Update PCB block
    task->vruntime += (int64_t)scaled;

    return scaled;
}


/* Core scheduler: account previous task and pick vruntime-minimum next task */
void do_scheduler(void)
{
    check_sleeping();

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    pcb_t *prev = current_running;

    // Account the previous task
    vruntime_count_end(prev);
    if (prev != &pid0_pcb && prev->status == TASK_RUNNING) {
        prev->status = TASK_READY;
        ready_queue_insert(prev);
    }

    // Prepare next task
    pcb_t *next;
    // if (list_empty(&ready_queue)) {
    //     next = &pid0_pcb;
    // } else {
    //     list_node_t *node = ready_queue.next;
    //     list_del(node);
    //     next = list_entry(node, pcb_t, list);
    // }

    // ============= Task specific logic for Task 5 ================

    // Check if all process's workload is zero
    int is_workload_all_zero = 1;
    list_node_t *cur = ready_queue.next;
    while (cur != &ready_queue) {
        pcb_t *cur_pcb = list_entry(cur, pcb_t, list);
        if (cur_pcb->workload != 0) {
            is_workload_all_zero = 0;
        }
        cur = cur->next;
    }

    // If all process's workload is zero, reset it to -1
    if (is_workload_all_zero) {
        list_node_t *cur = ready_queue.next;
        while (cur != &ready_queue) {
            pcb_t *cur_pcb = list_entry(cur, pcb_t, list);
            cur_pcb->workload = -1;

            cur = cur->next;
        }
    }

    if (is_workload_all_zero) {  // If all workload is zero, continue as usual
        if (list_empty(&ready_queue)) {
            next = &pid0_pcb;
        } else {
            list_node_t *node = ready_queue.next;
            list_del(node);
            next = list_entry(node, pcb_t, list);
        }
    } else { // Else select the next non-zero task
        if (list_empty(&ready_queue)) {
            next = &pid0_pcb;
        } else {
            list_node_t *cur = ready_queue.next;
            while (cur != &ready_queue) {
                pcb_t *cur_pcb = list_entry(cur, pcb_t, list);
                if (cur_pcb->workload != 0) {
                    break;
                }
                cur = cur->next;
            }
            list_del(cur);
            next = list_entry(cur, pcb_t, list);
        }
    }

    // =============================================================

    vruntime_count_start(next);
    next->status = TASK_RUNNING;
    current_running = next;

    switch_to(prev, next);
}

void do_sleep(uint32_t sleep_time)
{
    uint64_t now = get_ticks();
    uint64_t interval = (uint64_t)sleep_time * get_time_base();

    current_running->wakeup_time = now + interval;
    do_block(&current_running->list, &sleep_queue);
}

void do_block(list_node_t *pcb_node, list_head *queue)
{
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);
    pcb->status = TASK_BLOCKED;

    list_del(pcb_node);
    list_add_tail(pcb_node, queue);

    do_scheduler();
}

void do_unblock(list_node_t *pcb_node)
{
    list_del(pcb_node);
    pcb_t *pcb = list_entry(pcb_node, pcb_t, list);

    pcb->status = TASK_READY;
    pcb->wakeup_time = 0;

    ready_queue_insert(pcb);
}

/* Remember user-reported remaining work; scheduler uses it to rebalance time */
long do_set_sche_workload(long workload)
{
    if (current_running == &pid0_pcb) {
        return 0;
    }

    workload = CLAMP(workload, 0, SCHED_WORKLOAD_MAX_VALUE);

    current_running->workload = (int)workload;
    do_scheduler();
    return 0;
}
