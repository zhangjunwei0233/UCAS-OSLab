#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>
#include <os/string.h>

#include "lock_module.h"

typedef struct mbox_holder_entry
{
    pcb_t *task;
    int count;
} mbox_holder_entry_t;

static mailbox_t mboxes[MBOX_NUM];
static mbox_holder_entry_t mbox_refs[MBOX_NUM][NUM_MAX_TASK];

static void __holder_reset(mbox_holder_entry_t *table)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        table[i].task = NULL;
        table[i].count = 0;
    }
}

static mbox_holder_entry_t *__holder_find(mbox_holder_entry_t *table, pcb_t *task)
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

static mbox_holder_entry_t *__holder_alloc(mbox_holder_entry_t *table)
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

static void __mbox_track_open(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= MBOX_NUM || task == NULL) {
        return;
    }
    mbox_holder_entry_t *slot = __holder_find(mbox_refs[idx], task);
    if (slot == NULL) {
        slot = __holder_alloc(mbox_refs[idx]);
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
    mbox_holder_entry_t *slot = __holder_find(mbox_refs[idx], task);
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
    mailbox_t *mb = &mboxes[idx];
    mb->name[0] = '\0';
    mb->valid = 0;
    mb->ref_count = 0;
    mb->head = 0;
    mb->tail = 0;
    mb->data_count = 0;
    list_init(&mb->send_queue);
    list_init(&mb->recv_queue);
    while (!list_empty(&mb->send_queue)) {
        __mbox_wake_waiter(&mb->send_queue);
    }
    while (!list_empty(&mb->recv_queue)) {
        __mbox_wake_waiter(&mb->recv_queue);
    }
    __holder_reset(mbox_refs[idx]);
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
        __holder_reset(mbox_refs[i]);
    }
}

int do_mbox_open(char *name)
{
    if (name == NULL) {
        return -1;
    }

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

    if (empty_idx == -1) {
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

    if (msg_length > MAX_MBOX_LENGTH) {
        return -1;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    uint8_t *src = (uint8_t *)msg;
    int blocked = 0;

    while (1) {
        if (!mb->valid) {
            return -1;
        }

        if (msg_length > MAX_MBOX_LENGTH - mb->data_count) {
            do_block(&current_running->list, &mb->send_queue);
            blocked++;
            do_scheduler();
            continue;
        }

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
        if (!mb->valid) {
            return -1;
        }

        if (mb->data_count < msg_length) {
            do_block(&current_running->list, &mb->recv_queue);
            blocked++;
            do_scheduler();
            continue;
        }

        for (int i = 0; i < msg_length; i++) {
            dst[i] = mb->buffer[mb->head];
            mb->head = (mb->head + 1) % MAX_MBOX_LENGTH;
        }
        mb->data_count -= msg_length;

        __mbox_wake_waiter(&mb->send_queue);
        return blocked;
    }
}

int mailbox_detach_blocked(pcb_t *task, int is_send)
{
    if (task == NULL) {
        return 0;
    }

    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        if (!mb->valid) {
            continue;
        }
        list_head *queue = is_send ? &mb->send_queue : &mb->recv_queue;
        list_node_t *iter = queue->next;
        while (iter != queue) {
            if (iter == &task->list) {
                list_del(iter);
                return 1;
            }
            iter = iter->next;
        }
    }
    return 0;
}

void mailbox_release_dead_owner(pcb_t *task)
{
    if (task == NULL) {
        return;
    }

    for (int i = 0; i < MBOX_NUM; ++i) {
        mbox_holder_entry_t *slot = __holder_find(mbox_refs[i], task);
        if (slot == NULL || slot->count == 0) {
            continue;
        }
        int refs = slot->count;
        slot->task = NULL;
        slot->count = 0;
        __mbox_apply_ref_drop(i, refs);
    }
}
