#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>

#include "lock_module.h"

static barrier_t barriers[BARRIER_NUM];

static int __remove_from_queue(list_head *queue, pcb_t *task)
{
    if (queue == NULL || task == NULL) {
        return 0;
    }
    list_node_t *iter = queue->next;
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
        return -1;
    }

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
        return;
    }

    barrier_t *bar = &barriers[bar_idx];

    if (bar->key == -1 || bar->goal <= 0) {
        return;
    }

    bar->arrived++;

    if (bar->arrived < bar->goal) {
        do_block(&current_running->list, &bar->wait_queue);
        do_scheduler();
        return;
    }

    bar->arrived = 0;
    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        do_unblock(node);
    }
}

void do_barrier_destroy(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *bar = &barriers[bar_idx];

    if (bar->key == -1) {
        return;
    }

    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        do_unblock(node);
    }

    bar->key = -1;
    bar->goal = 0;
    bar->arrived = 0;
}

int barrier_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }

    for (int i = 0; i < BARRIER_NUM; ++i) {
        barrier_t *bar = &barriers[i];
        if (bar->key == -1 || bar->goal <= 0) {
            continue;
        }
        if (__remove_from_queue(&bar->wait_queue, task)) {
            if (bar->arrived > 0) {
                bar->arrived--;
            }
            return 1;
        }
    }
    return 0;
}
