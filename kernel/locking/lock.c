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

static void __mbox_wake_waiter(list_head *queue);

typedef struct lock_holder_entry
{
    pcb_t *task;
    int count;
} lock_holder_entry_t;

static lock_holder_entry_t sema_holders[SEMAPHORE_NUM][NUM_MAX_TASK];
static lock_holder_entry_t mbox_refs[MBOX_NUM][NUM_MAX_TASK];

static lock_holder_entry_t *__holder_find(lock_holder_entry_t *table,
                                          pcb_t *task, int length)
{
    if (task == NULL) {
        return NULL;
    }
    for (int i = 0; i < length; ++i) {
        if (table[i].task == task) {
            return &table[i];
        }
    }
    return NULL;
}

static lock_holder_entry_t *__holder_alloc(lock_holder_entry_t *table,
                                           int length)
{
    for (int i = 0; i < length; ++i) {
        if (table[i].task == NULL || table[i].count == 0) {
            table[i].task = NULL;
            table[i].count = 0;
            return &table[i];
        }
    }
    return NULL;
}

static void __holder_reset_row(lock_holder_entry_t *table, int length)
{
    for (int i = 0; i < length; ++i) {
        table[i].task = NULL;
        table[i].count = 0;
    }
}

static void __semaphore_track_down(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        return;
    }
    lock_holder_entry_t *table = sema_holders[idx];
    lock_holder_entry_t *slot =
        __holder_find(table, task, NUM_MAX_TASK);
    if (slot == NULL) {
        slot = __holder_alloc(table, NUM_MAX_TASK);
    }
    if (slot == NULL) {
        return;
    }
    slot->task = task;
    slot->count++;
}

static void __semaphore_track_up(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        return;
    }
    lock_holder_entry_t *slot =
        __holder_find(sema_holders[idx], task, NUM_MAX_TASK);
    if (slot == NULL || slot->count == 0) {
        return;
    }
    slot->count--;
    if (slot->count == 0) {
        slot->task = NULL;
    }
}

static void __semaphore_release_task(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        return;
    }
    lock_holder_entry_t *slot =
        __holder_find(sema_holders[idx], task, NUM_MAX_TASK);
    if (slot == NULL || slot->count == 0) {
        return;
    }

    semaphore_t *sema = &semaphores[idx];
    if (sema->key == -1 || sema->count < 0) {
        slot->task = NULL;
        slot->count = 0;
        return;
    }

    int release_times = slot->count;
    slot->task = NULL;
    slot->count = 0;
    for (int i = 0; i < release_times; ++i) {
        sema->count++;
        if (!list_empty(&sema->wait_queue)) {
            list_node_t *node = sema->wait_queue.next;
            do_unblock(node);
        }
    }
}

static void __mbox_track_open(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= MBOX_NUM || task == NULL) {
        return;
    }
    lock_holder_entry_t *table = mbox_refs[idx];
    lock_holder_entry_t *slot =
        __holder_find(table, task, NUM_MAX_TASK);
    if (slot == NULL) {
        slot = __holder_alloc(table, NUM_MAX_TASK);
    }
    if (slot == NULL) {
        return;
    }
    slot->task = task;
    slot->count++;
}

static int __mbox_track_close(int idx, pcb_t *task, int refs)
{
    if (idx < 0 || idx >= MBOX_NUM || task == NULL) {
        return 0;
    }
    lock_holder_entry_t *slot =
        __holder_find(mbox_refs[idx], task, NUM_MAX_TASK);
    if (slot == NULL || slot->count == 0) {
        return 0;
    }
    if (refs <= 0 || refs > slot->count) {
        refs = slot->count;
    }
    slot->count -= refs;
    if (slot->count == 0) {
        slot->task = NULL;
    }
    return refs;
}

static void __mbox_reset_mailbox(int idx)
{
    if (idx < 0 || idx >= MBOX_NUM) {
        return;
    }
    mailbox_t *mb = &mboxes[idx];
    mb->name[0] = '\0';
    mb->valid = 0;
    mb->ref_count = 0;
    mb->head = 0;
    mb->tail = 0;
    mb->data_count = 0;
    while (!list_empty(&mb->send_queue)) {
        __mbox_wake_waiter(&mb->send_queue);
    }
    while (!list_empty(&mb->recv_queue)) {
        __mbox_wake_waiter(&mb->recv_queue);
    }
    list_init(&mb->send_queue);
    list_init(&mb->recv_queue);
    __holder_reset_row(mbox_refs[idx], NUM_MAX_TASK);
}

static void __mbox_apply_ref_drop(int idx, int refs)
{
    if (idx < 0 || idx >= MBOX_NUM || refs <= 0) {
        return;
    }

    mailbox_t *mb = &mboxes[idx];
    if (!mb->valid) {
        return;
    }

    if (refs >= mb->ref_count) {
        __mbox_reset_mailbox(idx);
        return;
    }

    mb->ref_count -= refs;
}

static void __mbox_release_task(pcb_t *task)
{
    if (task == NULL) {
        return;
    }
    for (int i = 0; i < MBOX_NUM; ++i) {
        lock_holder_entry_t *slot =
            __holder_find(mbox_refs[i], task, NUM_MAX_TASK);
        if (slot == NULL || slot->count == 0) {
            continue;
        }
        int refs = slot->count;
        slot->count = 0;
        slot->task = NULL;
        __mbox_apply_ref_drop(i, refs);
    }
}

void init_locks(void)
{
    for (int i = 0; i < LOCK_NUM; ++i) {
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

    while (1) {
        if (mlock->key == -1) {
            return;
        }
        if (mlock->owner == -1) {
            mlock->owner = current_running->pid;
            return;
        }

        /* block current task when the lock is held */
        do_block(&current_running->list, &mlock->block_queue);
        do_scheduler();
    }
}

static void __mutex_unlock(mutex_lock_t *mlock)
{
    mlock->owner = -1;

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

    // Still need to wait
    if (bar->arrived < bar->goal) {
        do_block(&current_running->list, &bar->wait_queue);
        do_scheduler();
        return;
    }

    // Else, release wait queue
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

    // Release waiting queue
    while (!list_empty(&bar->wait_queue)) {
        list_node_t *node = bar->wait_queue.next;
        do_unblock(node);
    }

    bar->key = -1;
    bar->goal = 0;
    bar->arrived = 0;
}

/************************************************************/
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

void init_semaphores(void)
{
    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        list_init(&semaphores[i].wait_queue);
        semaphores[i].key = -1;
        semaphores[i].count = -1;
        __holder_reset_row(sema_holders[i], NUM_MAX_TASK);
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
        if (sema->key == -1 || sema->count < 0) {
            return;
        }

        if (sema->count > 0) {
            sema->count--;
            __semaphore_track_down(sema_idx, current_running);
            return;
        }

        do_block(&current_running->list, &sema->wait_queue);
        do_scheduler();
    }
}

void do_semaphore_up(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];

    if (sema->key == -1 || sema->count < 0) {
        return;
    }

    sema->count++;
    __semaphore_track_up(sema_idx, current_running);
    if (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        do_unblock(node);
    }
}

void do_semaphore_destroy(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];

    if (sema->key == -1 || sema->count < 0) {
        return;
    }

    // Release wait queue
    while (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        do_unblock(node);
    }

    sema->count = -1;
    sema->key = -1;
    __holder_reset_row(sema_holders[sema_idx], NUM_MAX_TASK);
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
    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        list_init(&mb->send_queue);
        list_init(&mb->recv_queue);
        mb->ref_count = 0;
        mb->valid = 0;
        mb->head = 0;
        mb->tail = 0;
        mb->data_count = 0;
        mb->name[0] = '\0';
        __holder_reset_row(mbox_refs[i], NUM_MAX_TASK);
    }
}

int do_mbox_open(char *name)
{
    if (name == NULL) {
        return -1;
    }

    // Try to find mbox by name, create if new
    int empty_idx = -1;

    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        if (mb->valid && strcmp(mb->name, name) == 0) {
            mb->ref_count++;
            __mbox_track_open(i, current_running);
            return i;
        }
        if (!mb->valid && empty_idx == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {  // Mbox full
        return -1;
    }

    mailbox_t *mb = &mboxes[empty_idx];
    list_init(&mb->send_queue);
    list_init(&mb->recv_queue);
    mb->ref_count = 1;
    mb->valid = 1;
    mb->head = 0;
    mb->tail = 0;
    mb->data_count = 0;
    strncpy(mb->name, name, MAX_MBOX_LENGTH - 1);
    mb->name[MAX_MBOX_LENGTH - 1] = '\0';
    __mbox_track_open(empty_idx, current_running);
    return empty_idx;
}

void do_mbox_close(int mbox_idx)
{
    if (!__mbox_valid_index(mbox_idx)) {
        return;
    }

    mailbox_t *mb = &mboxes[mbox_idx];

    if (!mb->valid || mb->ref_count <= 0) {
        return;
    }

    int removed = __mbox_track_close(mbox_idx, current_running, 1);
    if (removed <= 0) {
        return;
    }
    __mbox_apply_ref_drop(mbox_idx, removed);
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
        if (!mb->valid) {  // mbox must be valid
            return -1;
        }

        if (msg_length > MAX_MBOX_LENGTH - mb->data_count) {  // Send fail
            do_block(&current_running->list, &mb->send_queue);
            blocked++;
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
        if (!mb->valid) {  // Mbox must be valid
            return -1;
        }

        if (mb->data_count < msg_length) {  // Read fail
            do_block(&current_running->list, &mb->recv_queue);
            blocked++;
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
        return blocked;
    }
}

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

static int __detach_from_mutex(pcb_t *task)
{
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

static int __detach_from_barrier(pcb_t *task)
{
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

static int __detach_from_condition(pcb_t *task)
{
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

static int __detach_from_semaphore(pcb_t *task)
{
    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        semaphore_t *sema = &semaphores[i];
        if (sema->key == -1 || sema->count < 0) {
            continue;
        }
        if (__remove_from_queue(&sema->wait_queue, task)) {
            return 1;
        }
    }
    return 0;
}

static int __detach_from_mbox_queue(pcb_t *task, int is_send)
{
    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        if (!mb->valid) {
            continue;
        }
        list_head *queue = is_send ? &mb->send_queue : &mb->recv_queue;
        if (__remove_from_queue(queue, task)) {
            return 1;
        }
    }
    return 0;
}

int lock_detach_blocked_task(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }
    if (__detach_from_mutex(task)) {
        return 1;
    }
    if (__detach_from_barrier(task)) {
        return 1;
    }
    if (__detach_from_condition(task)) {
        return 1;
    }
    if (__detach_from_semaphore(task)) {
        return 1;
    }
    if (__detach_from_mbox_queue(task, 1)) {
        return 1;
    }
    if (__detach_from_mbox_queue(task, 0)) {
        return 1;
    }
    return 0;
}

void lock_release_dead_owner(pcb_t *task)
{
    if (task == NULL || task->pid <= 0) {
        return;
    }

    do_mutex_release_owner(task->pid);

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        __semaphore_release_task(i, task);
    }

    __mbox_release_task(task);
}
