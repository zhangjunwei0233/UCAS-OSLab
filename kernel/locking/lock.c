#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>

mutex_lock_t mlocks[LOCK_NUM];
barrier_t barriers[BARRIER_NUM];
condition_t conditions[CONDITION_NUM];

static void __enqueue_current(list_head *queue)
{
    pcb_t *task = current_running;
    task->status = TASK_BLOCKED;
    list_del(&task->list);
    list_add_tail(&task->list, queue);
}

void init_locks(void)
{
    for (int i = 0; i < LOCK_NUM; ++i) {
        spin_lock_init(&mlocks[i].lock);
        list_init(&mlocks[i].block_queue);
        /* key==-1 marks an unused slot */
        mlocks[i].key = -1;
        mlocks[i].owner = -1;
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

    mlock->owner = current_running->pid;
}

static void __mutex_unlock(mutex_lock_t *mlock)
{
    mlock->owner = -1;
    spin_lock_release(&mlock->lock);

    if (!list_empty(&mlock->block_queue)) {
        /* wake the first waiter so it can compete for the lock */
        list_node_t *node = mlock->block_queue.next;
        do_unblock(node);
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

/************************************************************/
void init_barriers(void)
{
    for (int i = 0; i < BARRIER_NUM; ++i) {
        spin_lock_init(&barriers[i].lock);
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
    spin_lock_acquire(&bar->lock);
    list_init(&bar->wait_queue);
    bar->key = key;
    bar->goal = goal;
    bar->arrived = 0;
    spin_lock_release(&bar->lock);
    return empty_idx;
}

void do_barrier_wait(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *bar = &barriers[bar_idx];

    spin_lock_acquire(&bar->lock);
    if (bar->key == -1 || bar->goal <= 0) {
        spin_lock_release(&bar->lock);
        return;
    }

    bar->arrived++;

    // Still need to wait
    if (bar->arrived < bar->goal) {
        __enqueue_current(&bar->wait_queue);
        spin_lock_release(&bar->lock);
        do_scheduler();
        return;
    }

    // Else, release wait queue
    bar->arrived = 0;
    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        do_unblock(node);
    }
    spin_lock_release(&bar->lock);
}

void do_barrier_destroy(int bar_idx)
{
    if (bar_idx < 0 || bar_idx >= BARRIER_NUM) {
        return;
    }

    barrier_t *bar = &barriers[bar_idx];

    spin_lock_acquire(&bar->lock);
    if (bar->key == -1) {
        spin_lock_release(&bar->lock);
        return;
    }

    // Release waiting queue
    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        do_unblock(node);
    }

    bar->key = -1;
    bar->goal = 0;
    bar->arrived = 0;
    spin_lock_release(&bar->lock);
}

/************************************************************/
void init_conditions(void)
{
    for (int i = 0; i < CONDITION_NUM; ++i) {
        spin_lock_init(&conditions[i].lock);
        list_init(&conditions[i].wait_queue);
        conditions[i].key = -1;
    }
}

int do_condition_init(int key)
{
    int empty_idx = -1;

    // Try to find an empty condifion variable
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
    spin_lock_acquire(&cond->lock);
    list_init(&cond->wait_queue);
    cond->key = key;
    spin_lock_release(&cond->lock);
    return empty_idx;
}

void do_condition_wait(int cond_idx, int mutex_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    spin_lock_acquire(&cond->lock);
    if (cond->key == -1) {
        spin_lock_release(&cond->lock);
        return;
    }

    __enqueue_current(&cond->wait_queue);
    spin_lock_release(&cond->lock);

    do_mutex_lock_release(mutex_idx); // Release mutex lock to avoid dead lock
    do_scheduler();
    do_mutex_lock_acquire(mutex_idx);
}

void do_condition_signal(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    spin_lock_acquire(&cond->lock);
    if (cond->key == -1) {
        spin_lock_release(&cond->lock);
        return;
    }

    if (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }

    spin_lock_release(&cond->lock);
}

void do_condition_broadcast(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    spin_lock_acquire(&cond->lock);
    if (cond->key == -1) {
        spin_lock_release(&cond->lock);
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }

    spin_lock_release(&cond->lock);
}

void do_condition_destroy(int cond_idx)
{
    if (cond_idx < 0 || cond_idx >= CONDITION_NUM) {
        return;
    }

    condition_t *cond = &conditions[cond_idx];

    spin_lock_acquire(&cond->lock);
    if (cond->key == -1) {
        spin_lock_release(&cond->lock);
        return;
    }

    while (!list_empty(&cond->wait_queue)) {
        list_node_t *node = cond->wait_queue.next;
        do_unblock(node);
    }

    cond->key = -1;
    spin_lock_release(&cond->lock);
}
