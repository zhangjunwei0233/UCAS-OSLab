#include <os/assert_utils.h>

#include <os/lock.h>
#include <os/list.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/uaccess.h>

#include "lock_module.h"

typedef struct mbox_holder_entry
{
    pcb_t *task;
    int count;
} mbox_holder_entry_t;

static mailbox_t mboxes[MBOX_NUM];
static mbox_holder_entry_t mbox_refs[MBOX_NUM][NUM_MAX_TASK];

static void _holder_reset(mbox_holder_entry_t *table)
{
    KERNEL_ASSERT(table != NULL);
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        table[i].task = NULL;
        table[i].count = 0;
    }
}

static mbox_holder_entry_t *_holder_find(mbox_holder_entry_t *table, pcb_t *task)
{
    KERNEL_ASSERT(table != NULL);
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task lookup in mailbox holder table");
        return NULL;
    }
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (table[i].task == task) {
            return &table[i];
        }
    }
    return NULL;
}

static mbox_holder_entry_t *_holder_alloc(mbox_holder_entry_t *table)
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

static void _mbox_wake_waiter(list_head *queue)
{
    KERNEL_ASSERT(queue != NULL);
    if (list_empty(queue)) {
        return;
    }
    list_node_t *node = queue->next;
    KERNEL_ASSERT(node != NULL);
    do_unblock(node);
}

static int _mbox_valid_index(int idx)
{
    return idx >= 0 && idx < MBOX_NUM;
}

static void _mbox_track_open(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= MBOX_NUM || task == NULL) {
        KERNEL_ASSERT_MSG(idx >= 0 && idx < MBOX_NUM, "mailbox index out of range in open");
        KERNEL_ASSERT_MSG(task != NULL, "NULL task opening mailbox");
        return;
    }
    mbox_holder_entry_t *slot = _holder_find(mbox_refs[idx], task);
    if (slot == NULL) {
        slot = _holder_alloc(mbox_refs[idx]);
    }
    if (slot == NULL) {
        KERNEL_ASSERT_MSG(slot != NULL, "mailbox ref alloc failed");
        return;
    }
    slot->task = task;
    slot->count++;
}

static int _mbox_track_close(int idx, pcb_t *task, int refs)
{
    if (idx < 0 || idx >= MBOX_NUM || task == NULL) {
        KERNEL_ASSERT_MSG(idx >= 0 && idx < MBOX_NUM, "mailbox index out of range in close");
        KERNEL_ASSERT_MSG(task != NULL, "NULL task closing mailbox");
        return 0;
    }
    mbox_holder_entry_t *slot = _holder_find(mbox_refs[idx], task);
    if (slot == NULL || slot->count == 0) {
        KERNEL_ASSERT_MSG(slot != NULL && slot->count > 0, "mailbox close with no refs");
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

static void _mbox_reset_mailbox(int idx)
{
    KERNEL_ASSERT(idx >= 0 && idx < MBOX_NUM);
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
        _mbox_wake_waiter(&mb->send_queue);
    }
    while (!list_empty(&mb->recv_queue)) {
        _mbox_wake_waiter(&mb->recv_queue);
    }
    _holder_reset(mbox_refs[idx]);
}

static void _mbox_apply_ref_drop(int idx, int refs)
{
    if (idx < 0 || idx >= MBOX_NUM || refs <= 0) {
        KERNEL_ASSERT_MSG(idx >= 0 && idx < MBOX_NUM, "mailbox index out of range in ref drop");
        KERNEL_ASSERT_MSG(refs > 0, "non-positive ref drop");
        return;
    }

    mailbox_t *mb = &mboxes[idx];
    if (!mb->valid) {
        return;
    }

    if (refs >= mb->ref_count) {
        _mbox_reset_mailbox(idx);
        return;
    }

    mb->ref_count -= refs;
}

void init_mbox(void)
{
    KERNEL_ASSERT(MBOX_NUM > 0);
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
        _holder_reset(mbox_refs[i]);
    }
}

int do_mbox_open(char *name)
{
    if (name == NULL) {
        KERNEL_ASSERT_MSG(name != NULL, "NULL mailbox name");
        return -1;
    }

    char kname[MAX_MBOX_LENGTH];
    if (copy_user_string(name, kname, sizeof(kname)) != 0) {
        KERNEL_ASSERT_MSG(0, "mailbox open copy_user_string failed");
        return -1;
    }

    int empty_idx = -1;

    for (int i = 0; i < MBOX_NUM; ++i) {
        mailbox_t *mb = &mboxes[i];
        if (mb->valid && strcmp(mb->name, kname) == 0) {
            mb->ref_count++;
            _mbox_track_open(i, current_running);
            return i;
        }
        if (!mb->valid && empty_idx == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        KERNEL_ASSERT_MSG(0, "no free mailbox slot");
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
    strncpy(mb->name, kname, MAX_MBOX_LENGTH - 1);
    mb->name[MAX_MBOX_LENGTH - 1] = '\0';
    _mbox_track_open(empty_idx, current_running);
    return empty_idx;
}

void do_mbox_close(int mbox_idx)
{
    if (!_mbox_valid_index(mbox_idx)) {
        KERNEL_ASSERT_MSG(0, "invalid mailbox index in close");
        return;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    KERNEL_ASSERT(mb != NULL);

    if (!mb->valid || mb->ref_count <= 0) {
        KERNEL_ASSERT_MSG(0, "closing invalid mailbox");
        return;
    }

    int removed = _mbox_track_close(mbox_idx, current_running, 1);
    if (removed <= 0) {
        return;
    }
    _mbox_apply_ref_drop(mbox_idx, removed);
}

int do_mbox_send(int mbox_idx, void *msg, int msg_length)
{
    if (!_mbox_valid_index(mbox_idx) || msg_length < 0 || msg == NULL) {
        KERNEL_ASSERT_MSG(0, "invalid mailbox send arguments");
        return -1;
    }

    if (msg_length == 0) {
        return 0;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    KERNEL_ASSERT(mb != NULL);
    char *user_src = (char *)msg;
    uint8_t staging[MAX_MBOX_LENGTH];
    int remaining = msg_length;
    int copied = 0;

    while (remaining > 0) {
        if (!mb->valid) {
            KERNEL_ASSERT_MSG(0, "send on invalid mailbox");
            return -1;
        }

        if (mb->data_count >= MAX_MBOX_LENGTH) {
            KERNEL_ASSERT(current_running != NULL);
            do_block(&current_running->list, &mb->send_queue);
            do_scheduler();
            continue;
        }

        int can_write = MAX_MBOX_LENGTH - mb->data_count;
        if (can_write > remaining) {
            can_write = remaining;
        }

        if (copy_from_user(staging, user_src + copied, can_write) != 0) {
            KERNEL_ASSERT_MSG(0, "mailbox send copy_from_user failed");
            return -1;
        }

        for (int i = 0; i < can_write; i++) {
            mb->buffer[mb->tail] = staging[i];
            mb->tail = (mb->tail + 1) % MAX_MBOX_LENGTH;
        }
        mb->data_count += can_write;
        copied += can_write;
        remaining -= can_write;

        _mbox_wake_waiter(&mb->recv_queue);
    }

    return msg_length;
}

int do_mbox_recv(int mbox_idx, void *msg, int msg_length)
{
    if (!_mbox_valid_index(mbox_idx) || msg_length < 0 || msg == NULL) {
        KERNEL_ASSERT_MSG(0, "invalid mailbox recv arguments");
        return -1;
    }

    if (msg_length == 0) {
        return 0;
    }

    mailbox_t *mb = &mboxes[mbox_idx];
    KERNEL_ASSERT(mb != NULL);
    char *user_dst = (char *)msg;
    uint8_t staging[MAX_MBOX_LENGTH];
    int remaining = msg_length;
    int copied = 0;

    while (remaining > 0) {
        if (!mb->valid) {
            KERNEL_ASSERT_MSG(0, "recv on invalid mailbox");
            return -1;
        }

        if (mb->data_count == 0) {
            KERNEL_ASSERT(current_running != NULL);
            do_block(&current_running->list, &mb->recv_queue);
            do_scheduler();
            continue;
        }

        int can_read = mb->data_count;
        if (can_read > remaining) {
            can_read = remaining;
        }

        for (int i = 0; i < can_read; i++) {
            staging[i] = mb->buffer[mb->head];
            mb->head = (mb->head + 1) % MAX_MBOX_LENGTH;
        }
        mb->data_count -= can_read;

        if (copy_to_user(user_dst + copied, staging, can_read) != 0) {
            KERNEL_ASSERT_MSG(0, "mailbox recv copy_to_user failed");
            return -1;
        }

        copied += can_read;
        remaining -= can_read;

        _mbox_wake_waiter(&mb->send_queue);
    }

    return msg_length;
}

int mailbox_detach_blocked(pcb_t *task, int is_send)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "NULL task in mailbox_detach_blocked");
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
        KERNEL_ASSERT_MSG(task != NULL, "NULL task releasing mailbox ownership");
        return;
    }

    for (int i = 0; i < MBOX_NUM; ++i) {
        mbox_holder_entry_t *slot = _holder_find(mbox_refs[i], task);
        if (slot == NULL || slot->count == 0) {
            continue;
        }
        int refs = slot->count;
        slot->task = NULL;
        slot->count = 0;
        _mbox_apply_ref_drop(i, refs);
    }
}
