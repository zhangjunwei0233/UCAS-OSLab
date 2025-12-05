#include <os/vm_manager.h>
#include <os/mm.h>
#include <os/kernel.h>
#include <os/debug_log.h>
#include <os/task.h>
#include <os/string.h>
#include <os/sched.h>
#include <os/smp.h>

/*
 * vm_manager.c
 *
 * Centralized book-keeping for user address spaces:
 *   - Tracks every 4 KB user page via vm_page_record_t so the swapper knows
 *     who owns a physical frame and where to write it on eviction.
 *   - Maintains a global LRU queue with a configurable resident-page budget.
 *   - Backs swapped pages with SD card slots and rehydrates them on demand
 *     during page faults.
 *   - Tears down the entire address space when the final PCB drops the
 *     vm_space_t reference, releasing both RAM and swap slots.
 */

/*=====================================================================*/
// SD Slots Management
/*=====================================================================*/

#define SWAP_BLOCKS_PER_PAGE (PAGE_SIZE / SECTOR_SIZE)
#define SWAP_BASE_BLOCK_ID 0x20000u

// Tracks SD swap slots (one bit per 4 KB page on disk).
static uint8_t swap_slot_bitmap[CONFIG_SWAP_SLOT_PAGES];
static size_t swap_slot_used;

/* Convert a slot index into the SD block number. */
static inline uintptr_t swap_slot_block(int slot)
{
    return SWAP_BASE_BLOCK_ID + (uint32_t)slot * SWAP_BLOCKS_PER_PAGE;
}

/* Grab a free swap slot */
static int swap_slot_alloc(void)
{
    for (int i = 0; i < CONFIG_SWAP_SLOT_PAGES; ++i) {
        if (swap_slot_bitmap[i] == 0) {
            swap_slot_bitmap[i] = 1;
            swap_slot_used++;
            return i;
        }
    }
    return -1;
}

/* Free a swap slot */
static void swap_slot_free(int slot)
{
    if (slot < 0 || slot >= CONFIG_SWAP_SLOT_PAGES) {
        return;
    }
    if (swap_slot_bitmap[slot] != 0) {
        swap_slot_bitmap[slot] = 0;
        if (swap_slot_used > 0) {
            swap_slot_used--;
        }
    }
}

/* Issue a BIOS SD write for the victim page. */
static int vm_write_slot(int slot, uintptr_t kva)
{
    uintptr_t pa = kva2pa(kva);
    unsigned block = swap_slot_block(slot);
    int ret = bios_sd_write((unsigned)pa, SWAP_BLOCKS_PER_PAGE, block);
    if (ret != 0) {
        DEBUG_LOG("swap", "vm_write_slot failed slot=%d block=0x%x\n",
                  slot, block);
    }
    return ret;
}

/* Read a swapped-out page back into memory. */
static int vm_read_slot(int slot, uintptr_t kva)
{
    uintptr_t pa = kva2pa(kva);
    unsigned block = swap_slot_block(slot);
    int ret = bios_sd_read((unsigned)pa, SWAP_BLOCKS_PER_PAGE, block);
    if (ret != 0) {
        DEBUG_LOG("swap", "vm_read_slot failed slot=%d block=0x%x\n",
                  slot, block);
    }
    return ret;
}

size_t vm_swap_total_bytes(void)
{
    return (size_t)CONFIG_SWAP_SLOT_PAGES * PAGE_SIZE;
}

size_t vm_swap_free_bytes(void)
{
    size_t used = swap_slot_used;
    if (used > CONFIG_SWAP_SLOT_PAGES) {
        used = CONFIG_SWAP_SLOT_PAGES;
    }
    return (size_t)(CONFIG_SWAP_SLOT_PAGES - used) * PAGE_SIZE;
}

/*=====================================================================*/
// VM Space Management
/*=====================================================================*/

// Global vm spaces list
static vm_space_t *vm_space_head;

/* Drop @space from the global singly linked list. */
static void vm_space_detach(vm_space_t *space)
{
    vm_space_t **cur = &vm_space_head;
    while (*cur != NULL) {
        if (*cur == space) {
            *cur = space->next;
            return;
        }
        cur = &(*cur)->next;
    }
}

/* Recursively free leaf tables and release book-keeping for each page. */
static void vm_free_l3(vm_space_t *space, PTE *pte, uintptr_t base_va)
{
    if (pte == NULL) {
        return;
    }
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        PTE entry = pte[i];
        if (entry == 0) {
            continue;
        }
        uintptr_t va = base_va + ((uintptr_t)i << NORMAL_PAGE_SHIFT);
        if (get_attribute(entry, _PAGE_PRESENT)) {
            uintptr_t kva = (uintptr_t)pa2kva(get_pa(entry));
            vm_track_forget(space, va);
            freePage(kva);
        } else if (get_attribute(entry, _PAGE_SOFT)) {
            vm_track_forget(space, va);
        }
        pte[i] = 0;
    }
    freePage((ptr_t)pte);
}

static void vm_free_l2(vm_space_t *space, PTE *pmd, uintptr_t base_va)
{
    if (pmd == NULL) {
        return;
    }
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        PTE entry = pmd[i];
        if (entry == 0) {
            continue;
        }
        uintptr_t child_base =
            base_va + ((uintptr_t)i << (NORMAL_PAGE_SHIFT + PPN_BITS));
        if (get_attribute(entry, _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)) {
            uintptr_t kva = (uintptr_t)pa2kva(get_pa(entry));
            vm_track_forget(space, child_base);
            freePage(kva);
            pmd[i] = 0;
            continue;
        }
        PTE *pte = (PTE *)pa2kva(get_pa(entry));
        vm_free_l3(space, pte, child_base);
        pmd[i] = 0;
    }
    freePage((ptr_t)pmd);
}

/* Tear down the user half of the page table and release the root page. */
static void vm_pgtable_release(vm_space_t *space)
{
    if (space == NULL || space->pgdir_pa == 0 ||
        space->pgdir_pa == PGDIR_PA) {
        return;
    }
    PTE *pgdir = (PTE *)pa2kva(space->pgdir_pa);
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        PTE entry = pgdir[i];
        if (entry == 0) {
            continue;
        }
        uint64_t user_mask = 1ull << (PPN_BITS - 1);
        if ((uint64_t)i & user_mask) {  // Don't free kernel mappings
            continue;
        }
        uintptr_t l2_base =
            ((uintptr_t)i << (NORMAL_PAGE_SHIFT + PPN_BITS * 2));
        if (get_attribute(entry, _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)) {
            uintptr_t kva = (uintptr_t)pa2kva(get_pa(entry));
            vm_track_forget(space, l2_base);
            freePage(kva);
            pgdir[i] = 0;
            continue;
        }
        PTE *pmd = (PTE *)pa2kva(get_pa(entry));
        vm_free_l2(space, pmd, l2_base);
        pgdir[i] = 0;
    }
    freePage(pa2kva(space->pgdir_pa));
    space->pgdir_pa = 0;
}

/* Find an existing vm_space for a given pgdir physical address. */
vm_space_t *vm_space_lookup(uintptr_t pgdir_pa)
{
    vm_space_t *cur = vm_space_head;
    while (cur != NULL) {
        if (cur->pgdir_pa == pgdir_pa) {
            return cur;
        }
        cur = cur->next;
    }
    return NULL;
}

/* Allocate a fresh vm_space descriptor for a newly created pgdir. */
vm_space_t *vm_space_create(uintptr_t pgdir_pa)
{
    vm_space_t *space = (vm_space_t *)allocPage(1);  // TODO: Allocating one page for a single vm_space_t might be wasting space.
    if (space == NULL) {
        DEBUG_LOG("swap", "vm_space_create failed for pgdir=0x%lx\n", pgdir_pa);
        return NULL;
    }
    memset(space, 0, PAGE_SIZE);
    space->pgdir_pa = pgdir_pa;
    space->refcnt = 1;
    space->next = vm_space_head;
    vm_space_head = space;
    return space;
}

/* Increment address-space refcount (threads share pgdir). */
void vm_space_get(vm_space_t *space)
{
    if (space == NULL) {
        return;
    }
    space->refcnt++;
}

/* Drop a reference to the address space and destroy it when refcount hits 0. */
void vm_space_put(vm_space_t *space)
{
    if (space == NULL || space->refcnt == 0) {
        return;
    }
    space->refcnt--;
    if (space->refcnt > 0) {
        return;
    }
    vm_space_detach(space);
    vm_pgtable_release(space);
    vm_track_forget_all(space);
    freePage((ptr_t)space);
}


/*=====================================================================*/
// VM Page Record Management
/*=====================================================================*/

// Simple slab for vm_page_record_t
static vm_page_record_t vm_page_pool[CONFIG_VM_MAX_TRACKED_PAGES];
static int vm_page_pool_ready;
static size_t vm_resident_count;

// Live resident user pages is inserted inside gloable LRU list
static LIST_HEAD(vm_lru_list);

// Free VM pages live in the free list
static vm_page_record_t *vm_page_free_list;

/* Lazily initialize the vm_page_record slab. */
static void vm_page_pool_init(void)
{
    if (vm_page_pool_ready) {
        return;
    }
    vm_page_pool_ready = 1;
    vm_page_free_list = NULL;
    for (int i = CONFIG_VM_MAX_TRACKED_PAGES - 1; i >= 0; --i) {
        vm_page_pool[i].next = vm_page_free_list;
        vm_page_free_list = &vm_page_pool[i];
    }
}

/* Allocate one record from the free pool */
static vm_page_record_t *vm_alloc_record(void)
{
    vm_page_pool_init();
    if (vm_page_free_list == NULL) {
        DEBUG_LOG("swap", "vm_alloc_record exhausted (limit=%d)\n",
                  CONFIG_VM_MAX_TRACKED_PAGES);
        return NULL;
    }

    // Remove from free list
    vm_page_record_t *rec = vm_page_free_list;
    vm_page_free_list = rec->next;

    // Initialize the record
    memset(rec, 0, sizeof(*rec));
    rec->swap_slot = -1;
    list_init(&rec->lru_node);
    return rec;
}

/* Return a record back to the free list. */
static void vm_free_record(vm_page_record_t *rec)
{
    if (rec == NULL) {
        return;
    }
    rec->next = vm_page_free_list;
    vm_page_free_list = rec;
}

/* Insert a record into the global LRU queue and bump resident counters. */
static void vm_lru_add(vm_page_record_t *rec)
{
    if (rec == NULL || (rec->flags & VM_PAGE_FLAG_RESIDENT)) {
        return;
    }
    list_add_tail(&rec->lru_node, &vm_lru_list);
    rec->flags |= VM_PAGE_FLAG_RESIDENT;
    rec->space->resident_pages++;
    vm_resident_count++;
}

/* Remove a record from the LRU queue and update counters. */
static void vm_lru_remove(vm_page_record_t *rec)
{
    if (rec == NULL || !(rec->flags & VM_PAGE_FLAG_RESIDENT)) {
        return;
    }
    list_del(&rec->lru_node);
    list_init(&rec->lru_node);
    rec->flags &= ~VM_PAGE_FLAG_RESIDENT;
    if (rec->space->resident_pages > 0) {
        rec->space->resident_pages--;
    }
    if (vm_resident_count > 0) {
        vm_resident_count--;
    }
}

/* Locate the tracking record for a canonical VA if it exists. */
static vm_page_record_t *vm_track_find_locked(vm_space_t *space, uintptr_t va)
{
    if (space == NULL) {
        return NULL;
    }
    uintptr_t aligned = ROUNDDOWN(va, PAGE_SIZE);
    vm_page_record_t *cur = space->page_list;
    while (cur != NULL) {
        if (cur->va == aligned) {
            return cur;
        }
        cur = cur->next;
    }
    return NULL;
}

vm_page_record_t *vm_track_find(vm_space_t *space, uintptr_t va)
{
    return vm_track_find_locked(space, va);
}

/* Create/update a tracking record whenever a new page frame is allocated. */
int vm_track_page_alloc(vm_space_t *space, uintptr_t va, uintptr_t kva)
{
    if (space == NULL) {
        return 0;
    }
    vm_page_record_t *rec = vm_track_find_locked(space, va);
    if (rec == NULL) { // If haven't been tracked, track it first
        rec = vm_alloc_record();
        if (rec == NULL) {
            DEBUG_LOG("swap", "vm_track_page_alloc failed (no record) va=0x%lx\n",
                      va);
            return -1;
        }
        rec->space = space;
        rec->va = ROUNDDOWN(va, PAGE_SIZE);
        rec->next = space->page_list;
        space->page_list = rec;
    }
    rec->kva = kva;
    rec->swap_slot = -1;
    rec->flags &= ~VM_PAGE_FLAG_PINNED;

    vm_lru_add(rec);
    return 0;
}

/* Forget one VPN (either after freeing the page or when exiting the process). */
void vm_track_forget(vm_space_t *space, uintptr_t va)
{
    if (space == NULL) {
        return;
    }
    uintptr_t aligned = ROUNDDOWN(va, PAGE_SIZE);
    vm_page_record_t **cur = &space->page_list;
    while (*cur != NULL) {
        vm_page_record_t *rec = *cur;
        if (rec->va == aligned) {
            *cur = rec->next;
            vm_lru_remove(rec);
            if (rec->swap_slot >= 0) {
                swap_slot_free(rec->swap_slot);
                if (space->swapped_pages > 0) {
                    space->swapped_pages--;
                }
                rec->swap_slot = -1;
            }
            vm_free_record(rec);
            return;
        }
        cur = &rec->next;
    }
}

/* Drop every tracking record associated with an address space. */
void vm_track_forget_all(vm_space_t *space)
{
    if (space == NULL) {
        return;
    }
    vm_page_record_t *cur = space->page_list;
    while (cur != NULL) {
        vm_page_record_t *next = cur->next;
        vm_lru_remove(cur);
        if (cur->swap_slot >= 0) {
            swap_slot_free(cur->swap_slot);
            if (space->swapped_pages > 0) {
                space->swapped_pages--;
            }
        }
        vm_free_record(cur);
        cur = next;
    }
    space->page_list = NULL;
    space->resident_pages = 0;
    space->swapped_pages = 0;
}

size_t vm_resident_pages(void)
{
    return vm_resident_count;
}

/*=====================================================================*/
// Swap Relevant
/*=====================================================================*/

/* Core replacement policy: walk the LRU list and skip pinned pages. */
static vm_page_record_t *vm_pick_victim(void)
{
    if (list_empty(&vm_lru_list)) {
        return NULL;
    }
    list_node_t *node = vm_lru_list.next;
    while (node != &vm_lru_list) {
        vm_page_record_t *rec =
            list_entry(node, vm_page_record_t, lru_node);
        if (!(rec->flags & VM_PAGE_FLAG_PINNED)) {
            return rec;
        }
        node = node->next;
    }
    return NULL;
}

/* Write one resident page to swap and free its physical frame. */
int vm_swap_out_one(void)
{
    // Pick a victim
    vm_page_record_t *victim = vm_pick_victim();
    if (victim == NULL) {
        return -1;
    }

    uintptr_t pgdir_kva = (uintptr_t)pa2kva(victim->space->pgdir_pa);
    PTE *pte = get_user_pte(pgdir_kva, victim->va, 0);
    if (pte == NULL || !get_attribute(*pte, _PAGE_PRESENT)) {
        return -1;
    }

    // Allocate a free slot
    int slot = swap_slot_alloc();
    if (slot < 0) {
        DEBUG_LOG("swap", "vm_swap_out_one: no swap slot available\n");
        return -1;
    }

    // Write page to SD slot
    if (vm_write_slot(slot, victim->kva) != 0) {
        swap_slot_free(slot);
        return -1;
    }

    // Document in records
    victim->swap_slot = slot;
    victim->space->swapped_pages++;

    // Free this page in physical mem
    vm_lru_remove(victim);
    freePage(victim->kva);
    victim->kva = 0;

    // Modify corresponding PTE, mark PAGE_SOFT to indicate swapped
    PTE entry = 0;
    set_pfn(&entry, (uint64_t)slot);
    set_attribute(&entry, _PAGE_SOFT | _PAGE_USER);
    *pte = entry;

    local_flush_tlb_page(victim->va);
    /* Swap-out invalidates the frame globally so notify other harts too. */
    smp_tlb_broadcast(victim->va);
    return 0;
}

/* Keep evicting until we stay under the resident budget. */
int vm_ensure_page_budget(void)
{
    while (vm_resident_count >= CONFIG_VM_RESIDENT_LIMIT) {
        if (vm_swap_out_one() != 0) {
            return -1;
        }
    }
    return 0;
}

/* Handle faults on swapped-out PTEs: bring the data back into RAM. */
int vm_swap_in_page(vm_space_t *space, uintptr_t va, PTE *pte)
{
    if (space == NULL || pte == NULL) {
        return -1;
    }
    vm_page_record_t *rec = vm_track_find(space, va);
    if (rec == NULL || rec->swap_slot < 0) {
        DEBUG_LOG("swap", "vm_swap_in_page: missing swap record va=0x%lx\n", va);
        return -1;
    }

    // Swap out pages to make room
    if (vm_ensure_page_budget() != 0) {
        DEBUG_LOG("swap", "vm_swap_in_page: no resident budget\n");
        return -1;
    }

    // Allocate a Pysical Page Frame in mem
    uintptr_t new_page = allocPage(1);
    if (new_page == 0) {
        DEBUG_LOG("swap", "vm_swap_in_page: allocPage failed\n");
        return -1;
    }

    // Try to free the slot
    if (vm_read_slot(rec->swap_slot, new_page) != 0) {
        freePage(new_page);
        return -1;
    }
    swap_slot_free(rec->swap_slot);
    if (space->swapped_pages > 0) {
        space->swapped_pages--;
    }
    rec->swap_slot = -1;
    rec->kva = new_page;

    // Add the record back to LRU list
    vm_lru_add(rec);

    // Set corresponding PTE
    PTE entry = 0;
    set_pfn(&entry, kva2pa(new_page) >> NORMAL_PAGE_SHIFT);
    set_attribute(&entry,
                  _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                      _PAGE_EXEC | _PAGE_USER | _PAGE_ACCESSED | _PAGE_DIRTY);
    *pte = entry;

    uintptr_t flush_va = ROUNDDOWN(va, PAGE_SIZE);
    local_flush_tlb_page(flush_va);
    /* The page just faulted back in, so remote TLBs must observe the new PTE. */
    smp_tlb_broadcast(flush_va);
    return 0;
}
