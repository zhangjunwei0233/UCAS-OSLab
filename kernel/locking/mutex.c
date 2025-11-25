#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>
#include <os/string.h>

#include "lock_module.h"

static mutex_lock_t mlocks[LOCK_NUM];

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

static void __mutex_unlock(mutex_lock_t *mlock)
{
    mlock->owner = -1;

    if (!list_empty(&mlock->block_queue)) {
        list_node_t *node = mlock->block_queue.next;
        do_unblock(node);
    }
}

void init_locks(void)
{
    for (int i = 0; i < LOCK_NUM; ++i) {
        list_init(&mlocks[i].block_queue);
        mlocks[i].key = -1;
        mlocks[i].owner = -1;
    }
}

int do_mutex_lock_init(int key)
{
    int empty_idx = -1;

    for (int i = 0; i < LOCK_NUM; ++i) {
        if (mlocks[i].key == key) {
            return i;
        }
        if (empty_idx == -1 && mlocks[i].key == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        return -1;
    }

    mlocks[empty_idx].key = key;
    return empty_idx;
}

void do_mutex_lock_acquire(int mlock_idx)
{
    if (mlock_idx < 0 || mlock_idx >= LOCK_NUM) {
        return;
    }

    mutex_lock_t *mlock = &mlocks[mlock_idx];

    while (1) {
        if (mlock->key == -1) {
            return;
        }
        if (mlock->owner == -1) {
            mlock->owner = current_running->pid;
            return;
        }

        do_block(&current_running->list, &mlock->block_queue);
        do_scheduler();
    }
}

void do_mutex_lock_release(int mlock_idx)
{
    if (mlock_idx < 0 || mlock_idx >= LOCK_NUM) {
        return;
    }

    mutex_lock_t *mlock = &mlocks[mlock_idx];

    if (mlock->owner != current_running->pid) {
        return;
    }

    __mutex_unlock(mlock);
}

void do_mutex_release_owner(pid_t owner)
{
    if (owner <= 0) {
        return;
    }

    for (int i = 0; i < LOCK_NUM; ++i) {
        mutex_lock_t *mlock = &mlocks[i];
        if (mlock->owner == owner) {
            __mutex_unlock(mlock);
        }
    }
}

int mutex_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }

    for (int i = 0; i < LOCK_NUM; ++i) {
        mutex_lock_t *mlock = &mlocks[i];
        if (mlock->key == -1) {
            continue;
        }
        if (__remove_from_queue(&mlock->block_queue, task)) {
            return 1;
        }
    }
    return 0;
}
