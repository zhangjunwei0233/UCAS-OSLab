#include <os/assert_utils.h>

#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>
#include <os/string.h>

#include "lock_module.h"

static mutex_lock_t mlocks[LOCK_NUM];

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

static void _mutex_unlock(mutex_lock_t *mlock)
{
    KERNEL_ASSERT(mlock != NULL);
    mlock->owner = -1;

    if (!list_empty(&mlock->block_queue)) {
        list_node_t *node = mlock->block_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }
}

void init_locks(void)
{
    KERNEL_ASSERT(LOCK_NUM > 0);
    for (int i = 0; i < LOCK_NUM; ++i) {
        list_init(&mlocks[i].block_queue);
        mlocks[i].key = -1;
        mlocks[i].owner = -1;
    }
}

int do_mutex_lock_init(int key)
{
    KERNEL_ASSERT(key >= 0);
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
        KERNEL_ASSERT_MSG(0, "invalid mutex index");
        return;
    }

    mutex_lock_t *mlock = &mlocks[mlock_idx];
    KERNEL_ASSERT(mlock != NULL);

    while (1) {
        if (mlock->key == -1) {
            KERNEL_ASSERT_MSG(0, "acquiring uninitialized mutex");
            return;
        }
        if (mlock->owner == -1) {
            KERNEL_ASSERT(current_running != NULL);
            mlock->owner = current_running->pid;
            return;
        }

        KERNEL_ASSERT(current_running != NULL);
        do_block(&current_running->list, &mlock->block_queue);
        do_scheduler();
    }
}

void do_mutex_lock_release(int mlock_idx)
{
    if (mlock_idx < 0 || mlock_idx >= LOCK_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid mutex index for release");
        return;
    }

    mutex_lock_t *mlock = &mlocks[mlock_idx];
    KERNEL_ASSERT(mlock != NULL);

    if (mlock->owner != current_running->pid) {
        KERNEL_ASSERT_MSG(0, "mutex released by non-owner");
        return;
    }

    _mutex_unlock(mlock);
}

void do_mutex_release_owner(pid_t owner)
{
    if (owner <= 0) {
        KERNEL_ASSERT_MSG(owner > 0, "invalid owner pid");
        return;
    }

    for (int i = 0; i < LOCK_NUM; ++i) {
        mutex_lock_t *mlock = &mlocks[i];
        if (mlock->owner == owner) {
            _mutex_unlock(mlock);
        }
    }
}

int mutex_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in mutex_detach_blocked");
        return 0;
    }

    for (int i = 0; i < LOCK_NUM; ++i) {
        mutex_lock_t *mlock = &mlocks[i];
        if (mlock->key == -1) {
            continue;
        }
        if (_remove_from_queue(&mlock->block_queue, task)) {
            return 1;
        }
    }
    return 0;
}
