#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <os/string.h>
#include <atomic.h>

mutex_lock_t mlocks[LOCK_NUM];
barrier_t barriers[BARRIER_NUM];
condition_t conditions[CONDITION_NUM];
semaphore_t semaphores[SEMAPHORE_NUM];
mailbox_t mboxes[MBOX_NUM];
spin_lock_t mbox_table_lock;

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
        do_scheduler();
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

void init_semaphores(void)
{
    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        spin_lock_init(&semaphores[i].lock);
        list_init(&semaphores[i].wait_queue);
        semaphores[i].key = -1;
        semaphores[i].count = -1;
    }
}

int do_semaphore_init(int key, int init)
{
    if (init < 0) {
        return -1;
    }

    int empty_idx = -1;

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        if (semaphores[i].key == key) {
            return i;
        }
        if (empty_idx == -1 && semaphores[i].key == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) { // semaphores full
        return -1;
    }

    semaphore_t *sema = &semaphores[empty_idx];
    spin_lock_init(&sema->lock);
    list_init(&sema->wait_queue);
    sema->key = key;
    sema->count = init;
    return empty_idx;
}

void do_semaphore_down(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];

    while (1) {
        spin_lock_acquire(&sema->lock);

        if (sema->key == -1 || sema->count < 0) {
            spin_lock_release(&sema->lock);
            return;
        }

        if (sema->count > 0) {
            sema->count--;
            spin_lock_release(&sema->lock);
            return;
        }

        __enqueue_current(&sema->wait_queue);
        spin_lock_release(&sema->lock);
        do_scheduler();
    }
}

void do_semaphore_up(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];

    spin_lock_acquire(&sema->lock);
    if (sema->key == -1 || sema->count < 0) {
        spin_lock_release(&sema->lock);
        return;
    }

    sema->count++;
    if (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        do_unblock(node);
    }

    spin_lock_release(&sema->lock);
}

void do_semaphore_destroy(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];

    spin_lock_acquire(&sema->lock);
    if (sema->key == -1 || sema->count < 0) {
        spin_lock_release(&sema->lock);
        return;
    }

    // Release wait queue
    while (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        do_unblock(node);
    }

    sema->count = -1;
    sema->key = -1;

    spin_lock_release(&sema->lock);
}

/************************************************************/
static void __mbox_wake_waiter(list_head *queue)
{
    if (list_empty(queue)) {
        return;
    }
    list_node_t *node = queue->next;
    do_unblock(node);
}

static int __mbox_valid_index(int idx)
{
    return idx >= 0 && idx < MBOX_NUM;
}

void init_mbox(void)
{
    spin_lock_init(&mbox_table_lock);
    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        spin_lock_init(&mb->lock);
        list_init(&mb->send_queue);
        list_init(&mb->recv_queue);
        mb->ref_count = 0;
        mb->valid = 0;
        mb->head = 0;
        mb->tail = 0;
        mb->data_count = 0;
        mb->name[0] = '\0';
    }
}

int do_mbox_open(char *name)
{
    if (name == NULL) {
        return -1;
    }

    spin_lock_acquire(&mbox_table_lock);

    // Try to find mbox by name, create if new
    int empty_idx = -1;

    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        if (mb->valid && strcmp(mb->name, name) == 0) {
            mb->ref_count++;
            spin_lock_release(&mbox_table_lock);
            return i;
        }
        if (!mb->valid && empty_idx == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {  // Mbox full
        spin_lock_release(&mbox_table_lock);
        return -1;
    }

    mailbox_t *mb = &mboxes[empty_idx];
    spin_lock_acquire(&mb->lock);
    list_init(&mb->send_queue);
    list_init(&mb->recv_queue);
    mb->ref_count = 1;
    mb->valid = 1;
    mb->head = 0;
    mb->tail = 0;
    mb->data_count = 0;
    strncpy(mb->name, name, MAX_MBOX_LENGTH - 1);
    mb->name[MAX_MBOX_LENGTH - 1] = '\0';
    spin_lock_release(&mb->lock);

    spin_lock_release(&mbox_table_lock);
    return empty_idx;
}

void do_mbox_close(int mbox_idx)
{
    if (!__mbox_valid_index(mbox_idx)) {
        return;
    }

    spin_lock_acquire(&mbox_table_lock);

    mailbox_t *mb = &mboxes[mbox_idx];
    spin_lock_acquire(&mb->lock);

    if (!mb->valid || mb->ref_count <= 0) {
        spin_lock_release(&mb->lock);
        spin_lock_release(&mbox_table_lock);
        return;
    }

    mb->ref_count--;
    if (mb->ref_count > 0) {
        spin_lock_release(&mb->lock);
        spin_lock_release(&mbox_table_lock);
        return;
    }

    // If this is the last client, reset mbox
    mb->name[0] = '\0';
    mb->valid = 0;
    mb->head = 0;
    mb->tail = 0;
    mb->data_count = 0;

    while (!list_empty(&mb->send_queue)) {
        __mbox_wake_waiter(&mb->send_queue);
    }
    while (!list_empty(&mb->recv_queue)) {
        __mbox_wake_waiter(&mb->recv_queue);
    }

    spin_lock_release(&mb->lock);
    spin_lock_release(&mbox_table_lock);
}

int do_mbox_send(int mbox_idx, void *msg, int msg_length)
{
    if (!__mbox_valid_index(mbox_idx) || msg_length < 0 || msg == NULL) {
        return -1;
    }

    if (msg_length == 0) {
        return 0;
    }

    if (msg_length > MAX_MBOX_LENGTH) {  // Prevent dead loop
        return -1;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    uint8_t *src = (uint8_t *)msg;
    int blocked = 0;

    while (1) {
        spin_lock_acquire(&mb->lock);

        if (!mb->valid) {  // mbox must be valid
            spin_lock_release(&mb->lock);
            return -1;
        }

        if (msg_length > MAX_MBOX_LENGTH - mb->data_count) {  // Send fail
            __enqueue_current(&mb->send_queue);
            blocked++;
            spin_lock_release(&mb->lock);
            do_scheduler();
            continue;
        }

        // Copy msg into mbox
        for (int i = 0; i < msg_length; i++) {
            mb->buffer[mb->tail] = src[i];
            mb->tail = (mb->tail + 1) % MAX_MBOX_LENGTH;
        }
        mb->data_count += msg_length;

        __mbox_wake_waiter(&mb->recv_queue);
        spin_lock_release(&mb->lock);
        return blocked;
    }
}

int do_mbox_recv(int mbox_idx, void *msg, int msg_length)
{
    if (!__mbox_valid_index(mbox_idx) || msg_length < 0 || msg == NULL) {
        return -1;
    }

    if (msg_length == 0) {
        return 0;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    uint8_t *dst = (uint8_t *)msg;
    int blocked = 0;

    while (1) {
        spin_lock_acquire(&mb->lock);

        if (!mb->valid) {  // Mbox must be valid
            spin_lock_release(&mb->lock);
            return -1;
        }

        if (mb->data_count < msg_length) {  // Read fail
            __enqueue_current(&mb->recv_queue);
            blocked++;
            spin_lock_release(&mb->lock);
            do_scheduler();
            continue;
        }

        // Read msg from mbox
        for (int i = 0; i < msg_length; i++) {
            dst[i] = mb->buffer[mb->head];
            mb->head = (mb->head + 1) % MAX_MBOX_LENGTH;
        }
        mb->data_count -= msg_length;

        __mbox_wake_waiter(&mb->send_queue);
        spin_lock_release(&mb->lock);
        return blocked;
    }
}
