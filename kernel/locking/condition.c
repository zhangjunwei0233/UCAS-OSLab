#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>

#include "lock_module.h"

static condition_t conditions[CONDITION_NUM];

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

void init_conditions(void)
{
    for (int i = 0; i < CONDITION_NUM; ++i) {
        list_init(&conditions[i].wait_queue);
        conditions[i].key = -1;
    }
}

int do_condition_init(int key)
{
    int empty_idx = -1;

    for (int i = 0; i < CONDITION_NUM; ++i) {
        if (conditions[i].key == key) {
            return i;
        }
        if (empty_idx == -1 && conditions[i].key == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        return -1;
    }

    condition_t *cond = &conditions[empty_idx];
    list_init(&cond->wait_queue);
    cond->key = key;
    return empty_idx;
}

void do_condition_wait(int cond_idx, int mutex_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    if (cond->key == -1) {
        return;
    }

    do_block(&current_running->list, &cond->wait_queue);

    do_mutex_lock_release(mutex_idx);
    do_scheduler();
    do_mutex_lock_acquire(mutex_idx);
}

void do_condition_signal(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    if (cond->key == -1) {
        return;
    }

    if (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }
}

void do_condition_broadcast(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    if (cond->key == -1) {
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }
}

void do_condition_destroy(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    if (cond->key == -1) {
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }

    cond->key = -1;
}

int condition_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }

    for (int i = 0; i < CONDITION_NUM; ++i) {
        condition_t *cond = &conditions[i];
        if (cond->key == -1) {
            continue;
        }
        if (__remove_from_queue(&cond->wait_queue, task)) {
            return 1;
        }
    }
    return 0;
}
