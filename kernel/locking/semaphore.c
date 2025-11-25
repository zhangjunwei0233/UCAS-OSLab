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

static void __holder_reset(sema_holder_entry_t *table)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        table[i].task = NULL;
        table[i].count = 0;
    }
}

static sema_holder_entry_t *__holder_find(sema_holder_entry_t *table, pcb_t *task)
{
    if (task == NULL) {
        return NULL;
    }
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (table[i].task == task) {
            return &table[i];
        }
    }
    return NULL;
}

static sema_holder_entry_t *__holder_alloc(sema_holder_entry_t *table)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (table[i].task == NULL || table[i].count == 0) {
            table[i].task = NULL;
            table[i].count = 0;
            return &table[i];
        }
    }
    return NULL;
}

static void __semaphore_track_down(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= SEMAPHORE_NUM || task == NULL) {
        return;
    }
    sema_holder_entry_t *slot = __holder_find(sema_holders[idx], task);
    if (slot == NULL) {
        slot = __holder_alloc(sema_holders[idx]);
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
    sema_holder_entry_t *slot = __holder_find(sema_holders[idx], task);
    if (slot == NULL || slot->count == 0) {
        return;
    }
    slot->count--;
    if (slot->count == 0) {
        slot->task = NULL;
    }
}

void init_semaphores(void)
{
    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        list_init(&semaphores[i].wait_queue);
        semaphores[i].key = -1;
        semaphores[i].count = -1;
        __holder_reset(sema_holders[i]);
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

    if (empty_idx == -1) {
        return -1;
    }

    semaphore_t *sema = &semaphores[empty_idx];
    list_init(&sema->wait_queue);
    sema->key = key;
    sema->count = init;
    __holder_reset(sema_holders[empty_idx]);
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

    while (!list_empty(&sema->wait_queue)) {
        list_node_t *node = sema->wait_queue.next;
        do_unblock(node);
    }

    sema->count = -1;
    sema->key = -1;
    __holder_reset(sema_holders[sema_idx]);
}

int semaphore_detach_blocked(pcb_t *task)
{
    if (task == NULL) {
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
        return;
    }

    for (int i = 0; i < SEMAPHORE_NUM; ++i) {
        sema_holder_entry_t *slot = __holder_find(sema_holders[i], task);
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
                do_unblock(node);
            }
        }
    }
}
