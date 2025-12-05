#include <os/assert_utils.h>

#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>

#include "lock_module.h"

static barrier_t barriers[BARRIER_NUM];

static int _remove_from_queue(list_head *queue, pcb_t *task)
{
    KERNEL_ASSERT(queue != NULL);
    KERNEL_ASSERT(task != NULL);
    list_node_t *iter = queue->next;
    KERNEL_ASSERT(iter != NULL);
    while (iter != queue) {
        if (iter == &task->list) {
            list_del(iter);
            return 1;
        }
        iter = iter->next;
    }
    return 0;
}

void init_barriers(void)
{
    KERNEL_ASSERT(BARRIER_NUM > 0);
    for (int i = 0; i < BARRIER_NUM; ++i) {
        list_init(&barriers[i].wait_queue);
        barriers[i].key = -1;
        barriers[i].goal = 0;
        barriers[i].arrived = 0;
    }
}

int do_barrier_init(int key, int goal)
{
    if (goal <= 0) {
        KERNEL_ASSERT(goal > 0);
        return -1;
    }
    KERNEL_ASSERT(key >= 0);

    int empty_idx = -1;

    for (int i = 0; i < BARRIER_NUM; ++i) {
        if (barriers[i].key == key) {
            return i;
        }
        if (empty_idx == -1 && barriers[i].key == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        KERNEL_ASSERT_MSG(0, "no free barrier slot");
        return -1;
    }

    barrier_t *bar = &barriers[empty_idx];
    list_init(&bar->wait_queue);
    bar->key = key;
    bar->goal = goal;
    bar->arrived = 0;
    return empty_idx;
}

void do_barrier_wait(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid barrier index");
        return;
    }

    barrier_t *bar = &barriers[bar_idx];
    KERNEL_ASSERT(bar != NULL);

    if (bar->key == -1 || bar->goal <= 0) {
        KERNEL_ASSERT_MSG(0, "waiting on uninitialized barrier");
        return;
    }

    bar->arrived++;
    KERNEL_ASSERT(bar->arrived <= bar->goal);

    if (bar->arrived < bar->goal) {
        KERNEL_ASSERT(current_running != NULL);
        do_block(&current_running->list, &bar->wait_queue);
        do_scheduler();
        return;
    }

    bar->arrived = 0;
    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }
}

void do_barrier_destroy(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid barrier index for destroy");
        return;
    }

    barrier_t *bar = &barriers[bar_idx];
    KERNEL_ASSERT(bar != NULL);

    if (bar->key == -1) {
        KERNEL_ASSERT_MSG(0, "destroying uninitialized barrier");
        return;
    }

    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }

    bar->key = -1;
    bar->goal = 0;
    bar->arrived = 0;
}

int barrier_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in barrier_detach_blocked");
        return 0;
    }

    for (int i = 0; i < BARRIER_NUM; ++i) {
        barrier_t *bar = &barriers[i];
        if (bar->key == -1 || bar->goal <= 0) {
            continue;
        }
        if (_remove_from_queue(&bar->wait_queue, task)) {
            if (bar->arrived > 0) {
                bar->arrived--;
            }
            return 1;
        }
    }
    return 0;
}
