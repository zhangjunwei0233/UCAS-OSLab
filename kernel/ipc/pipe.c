#include <os/assert_utils.h>
#include <os/list.h>
#include <os/mm.h>
#include <os/pipe.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/uaccess.h>
#include <os/vm_manager.h>
#include <pgtable.h>

/*
 * Zero-copy "page pipes": senders donate full user pages, the kernel parks the
 * physical frames inside the pipe, and receivers remap the frames into their
 * own address space.  Each pipe owns a FIFO of page descriptors plus a wait
 * queue used when the FIFO is empty.
 */

#define PIPE_MAX          16
#define PIPE_NAME_MAX     32

typedef struct pipe_page_desc
{
    /* Singly-allocated descriptor describing one donated page. */
    list_node_t node;
    struct pipe_page_desc *next_free;
    uintptr_t kva;
    size_t length;
} pipe_page_desc_t;

typedef struct pipe_holder_entry
{
    pcb_t *task;
    int count;
} pipe_holder_entry_t;

typedef struct pipe_state
{
    /* Metadata for a single named pipe instance. */
    char name[PIPE_NAME_MAX];
    list_head page_queue;
    list_head wait_queue;
    size_t queued_bytes;
    int refcnt;
    int valid;
} pipe_state_t;

static pipe_state_t pipes[PIPE_MAX];
static pipe_holder_entry_t pipe_refs[PIPE_MAX][NUM_MAX_TASK];
static pipe_page_desc_t *pipe_desc_free_list;

static void pipe_holder_reset(int idx)
{
    /* Forget every per-task reference for a pipe slot. */
    KERNEL_ASSERT(idx >= 0 && idx < PIPE_MAX);
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        pipe_refs[idx][i].task = NULL;
        pipe_refs[idx][i].count = 0;
    }
}

static pipe_holder_entry_t *pipe_holder_find(int idx, pcb_t *task)
{
    if (idx < 0 || idx >= PIPE_MAX || task == NULL) {
        return NULL;
    }
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pipe_refs[idx][i].task == task) {
            return &pipe_refs[idx][i];
        }
    }
    return NULL;
}

static pipe_holder_entry_t *pipe_holder_alloc(int idx)
{
    if (idx < 0 || idx >= PIPE_MAX) {
        return NULL;
    }
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pipe_refs[idx][i].task == NULL || pipe_refs[idx][i].count == 0) {
            pipe_refs[idx][i].task = NULL;
            pipe_refs[idx][i].count = 0;
            return &pipe_refs[idx][i];
        }
    }
    return NULL;
}

static void pipe_track_open(int idx, pcb_t *task)
{
    pipe_holder_entry_t *entry = pipe_holder_find(idx, task);
    if (entry == NULL) {
        entry = pipe_holder_alloc(idx);
    }
    if (entry == NULL) {
        KERNEL_ASSERT_MSG(entry != NULL, "pipe holder alloc failed");
        return;
    }
    entry->task = task;
    entry->count++;
}

static int pipe_track_drop_all(int idx, pcb_t *task)
{
    pipe_holder_entry_t *entry = pipe_holder_find(idx, task);
    if (entry == NULL || entry->count == 0) {
        return 0;
    }
    int refs = entry->count;
    entry->count = 0;
    entry->task = NULL;
    return refs;
}

static int pipe_task_has_handle(int idx, pcb_t *task)
{
    pipe_holder_entry_t *entry = pipe_holder_find(idx, task);
    return entry != NULL && entry->count > 0;
}

static pipe_page_desc_t *pipe_desc_alloc(void)
{
    /*
     * Descriptors are slabbed out of a dedicated page so the kernel can track
     * arbitrarily many donated frames without fragmenting the general-purpose
     * allocator.  The caller gets an initialized descriptor ready for queueing.
     */
    if (pipe_desc_free_list == NULL) {
        ptr_t block = allocPage(1);
        if (block == 0) {
            return NULL;
        }
        size_t entries = PAGE_SIZE / sizeof(pipe_page_desc_t);
        KERNEL_ASSERT(entries > 0);
        if (entries == 0) {
            return NULL;
        }
        pipe_page_desc_t *desc_block = (pipe_page_desc_t *)block;
        for (size_t i = 0; i < entries; ++i) {
            desc_block[i].next_free = pipe_desc_free_list;
            pipe_desc_free_list = &desc_block[i];
        }
    }
    pipe_page_desc_t *desc = pipe_desc_free_list;
    pipe_desc_free_list = desc->next_free;
    list_init(&desc->node);
    desc->next_free = NULL;
    desc->kva = 0;
    desc->length = 0;
    return desc;
}

static void pipe_desc_free(pipe_page_desc_t *desc)
{
    /* Return a descriptor to the slab's free list. */
    if (desc == NULL) {
        KERNEL_ASSERT_MSG(desc != NULL, "pipe_desc_free NULL");
        return;
    }
    list_init(&desc->node);
    desc->kva = 0;
    desc->length = 0;
    desc->next_free = pipe_desc_free_list;
    pipe_desc_free_list = desc;
}

static void pipe_flush_waiters(pipe_state_t *pipe)
{
    /* Wake every receiver currently blocked on new data. */
    KERNEL_ASSERT(pipe != NULL);
    while (!list_empty(&pipe->wait_queue)) {
        list_node_t *node = pipe->wait_queue.next;
        do_unblock(node);
    }
}

static void pipe_reset(int idx)
{
    /*
     * Tear a pipe down completely: free outstanding donated pages, drop all
     * waiters, and release reference tracking so the slot can be reused.
     */
    KERNEL_ASSERT(idx >= 0 && idx < PIPE_MAX);
    pipe_state_t *pipe = &pipes[idx];
    while (!list_empty(&pipe->page_queue)) {
        pipe_page_desc_t *desc =
            list_entry(pipe->page_queue.next, pipe_page_desc_t, node);
        list_del(&desc->node);
        if (desc->kva != 0) {
            freePage(desc->kva);
        }
        pipe_desc_free(desc);
    }
    pipe_flush_waiters(pipe);
    list_init(&pipe->page_queue);
    list_init(&pipe->wait_queue);
    pipe->queued_bytes = 0;
    pipe->refcnt = 0;
    pipe->valid = 0;
    pipe->name[0] = '\0';
    pipe_holder_reset(idx);
}

static void pipe_drop_refs(int idx, int refs)
{
    /* Drop references and reclaim the slot when the last task closes it. */
    if (idx < 0 || idx >= PIPE_MAX || refs <= 0) {
        return;
    }
    pipe_state_t *pipe = &pipes[idx];
    if (!pipe->valid) {
        return;
    }
    if (refs >= pipe->refcnt) {
        pipe_reset(idx);
        return;
    }
    pipe->refcnt -= refs;
}

static int pipe_valid_index(int idx)
{
    return idx >= 0 && idx < PIPE_MAX;
}

static pipe_state_t *pipe_get(int idx)
{
    if (!pipe_valid_index(idx)) {
        return NULL;
    }
    pipe_state_t *pipe = &pipes[idx];
    if (!pipe->valid) {
        return NULL;
    }
    return pipe;
}

void init_pipe(void)
{
    /* Called once during boot to zero the descriptor slab and pipe table. */
    for (int i = 0; i < PIPE_MAX; ++i) {
        list_init(&pipes[i].page_queue);
        list_init(&pipes[i].wait_queue);
        pipes[i].queued_bytes = 0;
        pipes[i].refcnt = 0;
        pipes[i].valid = 0;
        pipes[i].name[0] = '\0';
        pipe_holder_reset(i);
    }
    pipe_desc_free_list = NULL;
}

static int pipe_copy_name(const char *user_name, char *out)
{
    if (user_name == NULL || out == NULL) {
        return -1;
    }
    if (copy_user_string(user_name, out, PIPE_NAME_MAX) != 0) {
        return -1;
    }
    if (out[0] == '\0') {
        return -1;
    }
    return 0;
}

int do_pipe_open(const char *name)
{
    /*
     * Pipes are reference-counted by name: whoever calls open first constructs
     * the pipe, subsequent callers bump refcnt until all handles close again.
     */
    if (current_running == NULL) {
        return -1;
    }
    char kname[PIPE_NAME_MAX];
    if (pipe_copy_name(name, kname) != 0) {
        return -1;
    }

    int empty_idx = -1;
    for (int i = 0; i < PIPE_MAX; ++i) {
        pipe_state_t *pipe = &pipes[i];
        if (pipe->valid && strcmp(pipe->name, kname) == 0) {
            pipe->refcnt++;
            pipe_track_open(i, current_running);
            return i;
        }
        if (!pipe->valid && empty_idx == -1) {
            empty_idx = i;
        }
    }

    if (empty_idx == -1) {
        return -1;
    }

    pipe_state_t *pipe = &pipes[empty_idx];
    strncpy(pipe->name, kname, PIPE_NAME_MAX);
    pipe->name[PIPE_NAME_MAX - 1] = '\0';
    list_init(&pipe->page_queue);
    list_init(&pipe->wait_queue);
    pipe->queued_bytes = 0;
    pipe->refcnt = 1;
    pipe->valid = 1;
    pipe_holder_reset(empty_idx);
    pipe_track_open(empty_idx, current_running);
    return empty_idx;
}

static int pipe_ensure_task_ready(int pipe_idx)
{
    /* Guard helper shared by give/take paths to validate the caller. */
    if (current_running == NULL) {
        return -1;
    }
    pipe_state_t *pipe = pipe_get(pipe_idx);
    if (pipe == NULL) {
        return -1;
    }
    if (!pipe_task_has_handle(pipe_idx, current_running)) {
        return -1;
    }
    if (current_running->vm_space == NULL || current_running->pgdir_pa == 0) {
        return -1;
    }
    return 0;
}

static int pipe_prepare_sender_page(vm_space_t *space, uintptr_t va, PTE *pte)
{
    /*
     * Ensure the sender has a resident page at VA.  If it lives in swap, pull
     * it back in so we can donate a real frame to the pipe.
     */
    if (pte == NULL || space == NULL) {
        return -1;
    }
    if (*pte == 0) {
        return -1;
    }
    if (!get_attribute(*pte, _PAGE_PRESENT)) {
        if (!get_attribute(*pte, _PAGE_SOFT)) {  // not allocated
            return -1;
        }
        if (vm_swap_in_page(space, va, pte) != 0) {  // Swapped out
            return -1;
        }
    }
    if (!get_attribute(*pte, _PAGE_PRESENT)) {
        return -1;
    }
    return 0;
}

static int pipe_extract_sender_page(vm_space_t *space, uintptr_t va,
                                    PTE *pte, uintptr_t *page_kva)
{
    /*
     * Remove the sender's mapping entirely, yielding the backing page so the
     * pipe owns it.  TLB entries for the VA are flushed to avoid stale aliases.
     */
    if (pipe_prepare_sender_page(space, va, pte) != 0) {
        return -1;
    }
    uintptr_t extracted = 0;
    if (vm_track_extract_page(space, va, &extracted) != 0) {
        return -1;
    }
    *pte = 0;
    uintptr_t flush_va = ROUNDDOWN(va, PAGE_SIZE);
    local_flush_tlb_page(flush_va);
    *page_kva = extracted;
    return 0;
}

static int pipe_prepare_dest_mapping(vm_space_t *space, PTE *pte, uintptr_t va)
{
    /*
     * Receiver already has something mapped at VA: drop it (and release swap
     * bookkeeping if necessary) before we splice in a donated page.
     */
    if (*pte == 0) {
        return 0;
    }
    if (get_attribute(*pte, _PAGE_PRESENT)) {  // Drop old mapping
        uintptr_t old_kva = (uintptr_t)pa2kva(get_pa(*pte));
        vm_track_forget(space, va);
        freePage(old_kva);
    } else if (get_attribute(*pte, _PAGE_SOFT)) {
        vm_track_forget(space, va);
    } else {
        return -1;
    }
    *pte = 0;
    return 0;
}

static int pipe_map_into_task(pcb_t *task, uintptr_t dst_va, uintptr_t kva)
{
    /*
     * Create a fresh mapping in the receiver's page tables that points at the
     * donated physical page, and track it so later exit/kill can clean up.
     */
    vm_space_t *space = task->vm_space;
    if (vm_ensure_space_budget(space) != 0) {
        return -1;
    }
    PTE *pgdir = (PTE *)pa2kva(task->pgdir_pa);
    PTE *pte = get_user_pte((uintptr_t)pgdir, dst_va, 1);
    if (pte == NULL) {
        return -1;
    }
    if (pipe_prepare_dest_mapping(space, pte, dst_va) != 0) {
        return -1;
    }
    set_pfn(pte, kva2pa(kva) >> NORMAL_PAGE_SHIFT);
    set_attribute(pte,
                  _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC |
                      _PAGE_USER | _PAGE_ACCESSED | _PAGE_DIRTY);
    if (vm_track_page_alloc(space, dst_va, kva) != 0) {
        *pte = 0;
        local_flush_tlb_page(ROUNDDOWN(dst_va, PAGE_SIZE));
        return -1;
    }
    local_flush_tlb_page(ROUNDDOWN(dst_va, PAGE_SIZE));
    return 0;
}

long do_pipe_give_pages(int pipe_idx, void *src, size_t length)
{
    /*
     * Donating is strictly page-based: args must be page aligned and the kernel
     * removes mappings one page at a time, enqueuing descriptors until either
     * the transfer completes or we hit allocation failures.
     */
    if (src == NULL || length == 0) {
        return 0;
    }
    if (pipe_ensure_task_ready(pipe_idx) != 0) {
        return -1;
    }
    if (((uintptr_t)src & (PAGE_SIZE - 1)) != 0) {
        return -1;
    }
    if ((length % PAGE_SIZE) != 0) {
        return -1;
    }

    pcb_t *task = current_running;
    vm_space_t *space = task->vm_space;
    PTE *pgdir = (PTE *)pa2kva(task->pgdir_pa);
    pipe_state_t *pipe = pipe_get(pipe_idx);
    if (pipe == NULL) {
        return -1;
    }

    size_t transferred = 0;
    while (transferred < length) {
        pipe_page_desc_t *desc = pipe_desc_alloc();
        if (desc == NULL) {
            break;
        }
        uintptr_t va = (uintptr_t)src + transferred;
        PTE *pte = get_user_pte((uintptr_t)pgdir, va, 0);
        if (pte == NULL) {
            pipe_desc_free(desc);
            break;
        }
        // Save sender msg into the page
        uintptr_t page_kva = 0;
        if (pipe_extract_sender_page(space, va, pte, &page_kva) != 0) {
            pipe_desc_free(desc);
            break;
        }
        desc->kva = page_kva;
        desc->length = PAGE_SIZE;
        list_add_tail(&desc->node, &pipe->page_queue);
        pipe->queued_bytes += PAGE_SIZE;
        transferred += PAGE_SIZE;
    }

    if (transferred > 0) {
        pipe_flush_waiters(pipe);
    }

    if (transferred == 0) {
        return -1;
    }
    return (long)transferred;
}

long do_pipe_take_pages(int pipe_idx, void *dst, size_t length)
{
    /*
     * Receivers block when the FIFO is empty, waking when senders donate more
     * pages.  Each descriptor is remapped into the caller's address space at
     * the requested destination VA before the kernel recycles the descriptor.
     */
    if (dst == NULL || length == 0) {
        return 0;
    }
    if (pipe_ensure_task_ready(pipe_idx) != 0) {
        return -1;
    }
    if (((uintptr_t)dst & (PAGE_SIZE - 1)) != 0) {
        return -1;
    }
    if ((length % PAGE_SIZE) != 0) {
        return -1;
    }

    pcb_t *task = current_running;
    pipe_state_t *pipe = pipe_get(pipe_idx);
    if (pipe == NULL) {
        return -1;
    }
    size_t remaining = length;
    uintptr_t base = (uintptr_t)dst;

    while (remaining > 0) {
        while (list_empty(&pipe->page_queue)) {  // Wait
            if (!pipe->valid) {
                long consumed = (long)(length - remaining);
                return consumed > 0 ? consumed : -1;
            }
            do_block(&task->list, &pipe->wait_queue);
            do_scheduler();
            if (!pipe->valid) {
                long consumed = (long)(length - remaining);
                return consumed > 0 ? consumed : -1;
            }
        }
        pipe_page_desc_t *desc =
            list_entry(pipe->page_queue.next, pipe_page_desc_t, node);
        list_del(&desc->node);
        pipe->queued_bytes -= desc->length;

        if (pipe_map_into_task(task, base, desc->kva) != 0) {
            list_add(&desc->node, &pipe->page_queue);
            pipe->queued_bytes += desc->length;
            long consumed = (long)(length - remaining);
            return consumed > 0 ? consumed : -1;
        }
        pipe_desc_free(desc);
        base += PAGE_SIZE;
        remaining -= PAGE_SIZE;
    }

    if (remaining == 0) {
        return (long)length;
    }
    long consumed = (long)(length - remaining);
    return consumed > 0 ? consumed : -1;
}

int pipe_detach_blocked_task(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }
    for (int i = 0; i < PIPE_MAX; ++i) {
        pipe_state_t *pipe = &pipes[i];
        if (!pipe->valid) {
            continue;
        }
        list_node_t *iter = pipe->wait_queue.next;
        while (iter != &pipe->wait_queue) {
            if (iter == &task->list) {
                list_del(iter);
                return 1;
            }
            iter = iter->next;
        }
    }
    return 0;
}

void pipe_release_dead_owner(pcb_t *task)
{
    if (task == NULL) {
        return;
    }
    for (int i = 0; i < PIPE_MAX; ++i) {
        int refs = pipe_track_drop_all(i, task);
        if (refs > 0) {
            pipe_drop_refs(i, refs);
        }
    }
}
