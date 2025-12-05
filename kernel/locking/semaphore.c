#include <os/assert_utils.h>

#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>

#include "lock_module.h"

typedef struct sema_holder_entry
{
    pcb_t *task;
    int count;
} sema_holder_entry_t;

static semaphore_t semaphores[SEMAPHORE_NUM];
static sema_holder_entry_t sema_holders[SEMAPHORE_NUM][NUM_MAX_TASK];

static void _holder_reset(sema_holder_entry_t *table)
{
    KERNEL_ASSERT(table != NULL);
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        table[i].task = NULL;
        table[i].count = 0;
    }
}

static sema_holder_entry_t *_holder_find(sema_holder_entry_t *table, pcb_t *task)
{
    KERNEL_ASSERT(table != NULL);
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task lookup in semaphore holder table");
        return NULL;
    }
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (table[i].task == task) {
            return &table[i];
        }
    }
    return NULL;
}

static sema_holder_entry_t *_holder_alloc(sema_holder_entry_t *table)
{
    KERNEL_ASSERT(table != NULL);
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (table[i].task == NULL || table[i].count == 0) {
            table[i].task = NULL;
            table[i].count = 0;
            return &table[i];
        }
    }
    return NULL;
}

static void _semaphore_track_down(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in semaphore track down");
        KERNEL_ASSERT_MSG(idx >= 0 && idx < SEMAPHORE_NUM, "semaphore index out of range");
        return;
    }
    sema_holder_entry_t *slot = _holder_find(sema_holders[idx], task);
    if (slot == NULL) {
        slot = _holder_alloc(sema_holders[idx]);
    }
    if (slot == NULL) {
        KERNEL_ASSERT_MSG(slot != NULL, "failed to allocate semaphore holder slot");
        return;
    }
    slot->task = task;
    slot->count++;
}

static void _semaphore_track_up(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in semaphore track up");
        KERNEL_ASSERT_MSG(idx >= 0 && idx < SEMAPHORE_NUM, "semaphore index out of range");
        return;
    }
    sema_holder_entry_t *slot = _holder_find(sema_holders[idx], task);
    if (slot == NULL || slot->count == 0) {
        KERNEL_ASSERT_MSG(slot != NULL && slot->count > 0, "invalid semaphore holder slot");
        return;
    }
    slot->count--;
    if (slot->count == 0) {
        slot->task = NULL;
    }
}

void init_semaphores(void)
{
    KERNEL_ASSERT(SEMAPHORE_NUM > 0);
    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        list_init(&semaphores[i].wait_queue);
        semaphores[i].key = -1;
        semaphores[i].count = -1;
        _holder_reset(sema_holders[i]);
    }
}

int do_semaphore_init(int key, int init)
{
    if (init < 0) {
        KERNEL_ASSERT(init >= 0);
        return -1;
    }
    KERNEL_ASSERT(key >= 0);

    int empty_idx = -1;

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        if (semaphores[i].key == key) {
            return i;
        }
        if (empty_idx == -1 && semaphores[i].key == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        KERNEL_ASSERT_MSG(0, "no free semaphore slot");
        return -1;
    }

    semaphore_t *sema = &semaphores[empty_idx];
    list_init(&sema->wait_queue);
    sema->key = key;
    sema->count = init;
    _holder_reset(sema_holders[empty_idx]);
    return empty_idx;
}

void do_semaphore_down(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid semaphore index");
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];
    KERNEL_ASSERT(sema != NULL);

    while (1) {
        if (sema->key == -1 || sema->count < 0) {
            KERNEL_ASSERT_MSG(0, "using uninitialized semaphore");
            return;
        }

        if (sema->count > 0) {
            sema->count--;
            KERNEL_ASSERT(current_running != NULL);
            _semaphore_track_down(sema_idx, current_running);
            return;
        }

        KERNEL_ASSERT(current_running != NULL);
        do_block(&current_running->list, &sema->wait_queue);
        do_scheduler();
    }
}

void do_semaphore_up(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid semaphore index for up");
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];
    KERNEL_ASSERT(sema != NULL);

    if (sema->key == -1 || sema->count < 0) {
        KERNEL_ASSERT_MSG(0, "up on uninitialized semaphore");
        return;
    }

    sema->count++;
    KERNEL_ASSERT(current_running != NULL);
    _semaphore_track_up(sema_idx, current_running);
    if (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }
}

void do_semaphore_destroy(int sema_idx)
{
    if (sema_idx < 0 || sema_idx >= SEMAPHORE_NUM) {
        KERNEL_ASSERT_MSG(0, "invalid semaphore index for destroy");
        return;
    }

    semaphore_t *sema = &semaphores[sema_idx];
    KERNEL_ASSERT(sema != NULL);

    if (sema->key == -1 || sema->count < 0) {
        KERNEL_ASSERT_MSG(0, "destroying uninitialized semaphore");
        return;
    }

    while (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        KERNEL_ASSERT(node != NULL);
        do_unblock(node);
    }

    sema->count = -1;
    sema->key = -1;
    _holder_reset(sema_holders[sema_idx]);
}

int semaphore_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in semaphore_detach_blocked");
        return 0;
    }

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        semaphore_t *sema = &semaphores[i];
        if (sema->key == -1 || sema->count < 0) {
            continue;
        }
        list_node_t *iter = sema->wait_queue.next;
        while (iter != &sema->wait_queue) {
            if (iter == &task->list) {
                list_del(iter);
                return 1;
            }
            iter = iter->next;
        }
    }
    return 0;
}

void semaphore_release_dead_owner(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task releasing semaphore ownership");
        return;
    }

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        sema_holder_entry_t *slot = _holder_find(sema_holders[i], task);
        if (slot == NULL || slot->count == 0) {
            continue;
        }

        semaphore_t *sema = &semaphores[i];
        if (sema->key == -1 || sema->count < 0) {
            slot->task = NULL;
            slot->count = 0;
            continue;
        }

        int times = slot->count;
        slot->task = NULL;
        slot->count = 0;
        for (int k = 0; k < times; ++k) {
            sema->count++;
            if (!list_empty(&sema->wait_queue)) {
                list_node_t *node = sema->wait_queue.next;
                KERNEL_ASSERT(node != NULL);
                do_unblock(node);
            }
        }
    }
}
