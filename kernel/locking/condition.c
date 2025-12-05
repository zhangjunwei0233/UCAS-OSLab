#include <os/assert_utils.h>

#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>

#include "lock_module.h"

static condition_t conditions[CONDITION_NUM];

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

void init_conditions(void)
{
    KERNEL_ASSERT(CONDITION_NUM > 0);
    for (int i = 0; i < CONDITION_NUM; ++i) {
        list_init(&conditions[i].wait_queue);
        conditions[i].key = -1;
    }
}

int do_condition_init(int key)
{
    KERNEL_ASSERT(key >= 0);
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
        KERNEL_ASSERT_MSG(0, "no free condition slot");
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
        KERNEL_ASSERT_MSG(0, "invalid condition index");
        return;
    }
    KERNEL_ASSERT(mutex_idx >= 0);

    condition_t *cond = &conditions[cond_idx];
    KERNEL_ASSERT(cond != NULL);

    if (cond->key == -1) {
        KERNEL_ASSERT_MSG(0, "waiting on uninitialized condition");
        return;
    }

    KERNEL_ASSERT(current_running != NULL);
    do_block(&current_running->list, &cond->wait_queue);

    do_mutex_lock_release(mutex_idx);
    do_scheduler();
    do_mutex_lock_acquire(mutex_idx);
}

void do_condition_signal(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid condition index for signal");
        return;
    }

    condition_t *cond = &conditions[cond_idx];
    KERNEL_ASSERT(cond != NULL);

    if (cond->key == -1) {
        KERNEL_ASSERT_MSG(0, "signaling uninitialized condition");
        return;
    }

    if (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }
}

void do_condition_broadcast(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid condition index for broadcast");
        return;
    }

    condition_t *cond = &conditions[cond_idx];
    KERNEL_ASSERT(cond != NULL);

    if (cond->key == -1) {
        KERNEL_ASSERT_MSG(0, "broadcast on uninitialized condition");
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }
}

void do_condition_destroy(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid condition index for destroy");
        return;
    }

    condition_t *cond = &conditions[cond_idx];
    KERNEL_ASSERT(cond != NULL);

    if (cond->key == -1) {
        KERNEL_ASSERT_MSG(0, "destroying uninitialized condition");
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }

    cond->key = -1;
}

int condition_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in condition_detach_blocked");
        return 0;
    }

    for (int i = 0; i < CONDITION_NUM; ++i) {
        condition_t *cond = &conditions[i];
        if (cond->key == -1) {
            continue;
        }
        if (_remove_from_queue(&cond->wait_queue, task)) {
            return 1;
        }
    }
    return 0;
}
