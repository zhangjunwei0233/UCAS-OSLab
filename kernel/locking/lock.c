#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>

mutex_lock_t mlocks[LOCK_NUM];

void init_locks(void)
{
    for (int i = 0; i < LOCK_NUM; ++i) {
        spin_lock_init(&mlocks[i].lock);
        list_init(&mlocks[i].block_queue);
        /* key==-1 marks an unused slot */
        mlocks[i].key = -1;
    }
}

void spin_lock_init(spin_lock_t *lock)
{
    lock->status = UNLOCKED;
}

int spin_lock_try_acquire(spin_lock_t *lock)
{
    return atomic_swap(LOCKED, (ptr_t)&lock->status) == UNLOCKED;
}

void spin_lock_acquire(spin_lock_t *lock)
{
    /* simple spin until we successfully swap the state */
    while (!spin_lock_try_acquire(lock)) {
        ;
    }
}

void spin_lock_release(spin_lock_t *lock)
{
    lock->status = UNLOCKED;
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

    while (!spin_lock_try_acquire(&mlock->lock)) {
        /* block current task when the lock is held */
        do_block(&current_running->list, &mlock->block_queue);
    }
}

void do_mutex_lock_release(int mlock_idx)
{
    if (mlock_idx < 0 || mlock_idx >= LOCK_NUM) {
        return;
    }

    mutex_lock_t *mlock = &mlocks[mlock_idx];

    spin_lock_release(&mlock->lock);

    if (!list_empty(&mlock->block_queue)) {
        /* wake the first waiter so it can compete for the lock */
        list_node_t *node = mlock->block_queue.next;
        do_unblock(node);
    }
}
