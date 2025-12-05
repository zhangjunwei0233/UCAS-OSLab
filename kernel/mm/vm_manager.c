#include <os/assert_utils.h>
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
    KERNEL_ASSERT(CONFIG_SWAP_SLOT_PAGES > 0);
    for (int i = 0; i < CONFIG_SWAP_SLOT_PAGES; ++i) {
        if (swap_slot_bitmap[i] == 0) {
            swap_slot_bitmap[i] = 1;
            swap_slot_used++;
            KERNEL_ASSERT(swap_slot_used <= CONFIG_SWAP_SLOT_PAGES);
            return i;
        }
    }
    return -1;
}

/* Free a swap slot */
static void swap_slot_free(int slot)
{
    if (slot < 0 || slot >= CONFIG_SWAP_SLOT_PAGES) {
        KERNEL_ASSERT_MSG(slot >= 0 && slot < CONFIG_SWAP_SLOT_PAGES,
                          "swap_slot_free invalid slot");
        return;
    }
    if (swap_slot_bitmap[slot] != 0) {
        swap_slot_bitmap[slot] = 0;
        if (swap_slot_used > 0) {
            swap_slot_used--;
        }
    } else {
        KERNEL_ASSERT_MSG(0, "swap_slot_free double free");
    }
}

/* Issue a BIOS SD write for the victim page. */
static int vm_write_slot(int slot, uintptr_t kva)
{
    KERNEL_ASSERT(slot >= 0 && slot < CONFIG_SWAP_SLOT_PAGES);
    KERNEL_ASSERT(kva != 0);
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
    KERNEL_ASSERT(slot >= 0 && slot < CONFIG_SWAP_SLOT_PAGES);
    KERNEL_ASSERT(kva != 0);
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
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_space_detach NULL space");
        return;
    }
    vm_space_t **cur = &vm_space_head;
    int detached = 0;
    while (*cur != NULL) {
        if (*cur == space) {
            *cur = space->next;
            detached = 1;
            break;
        }
        cur = &(*cur)->next;
    }
    KERNEL_ASSERT_MSG(detached, "vm_space_detach missing target");
}

/* Recursively free leaf tables and release book-keeping for each page. */
static void vm_free_l3(vm_space_t *space, PTE *pte, uintptr_t base_va)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_free_l3 NULL space");
        return;
    }
    KERNEL_ASSERT(space->pgdir_pa != 0);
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
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_free_l2 NULL space");
        return;
    }
    KERNEL_ASSERT(space->pgdir_pa != 0);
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
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_pgtable_release NULL space");
        return;
    }
    if (space->pgdir_pa == 0) {
        KERNEL_ASSERT_MSG(space->pgdir_pa != 0, "vm_pgtable_release missing pgdir");
        return;
    }
    if (space->pgdir_pa == PGDIR_PA) {
        KERNEL_ASSERT_MSG(space->pgdir_pa != PGDIR_PA, "vm_pgtable_release kernel pgdir");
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
    KERNEL_ASSERT(pgdir_pa != 0);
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
    KERNEL_ASSERT(pgdir_pa != 0);
    KERNEL_ASSERT(pgdir_pa != PGDIR_PA);
    vm_space_t *space = (vm_space_t *)allocPage(1);  // TODO: Allocating one page for a single vm_space_t might be wasting space.
    if (space == NULL) {
        DEBUG_LOG("swap", "vm_space_create failed for pgdir=0x%lx\n", pgdir_pa);
        return NULL;
    }
    memset(space, 0, PAGE_SIZE);
    space->pgdir_pa = pgdir_pa;
    space->refcnt = 1;
    space->resident_limit = CONFIG_VM_RESIDENT_LIMIT_PER_PROCESS;
    KERNEL_ASSERT(space->resident_limit > 0);
    list_init(&space->resident_fifo);
    space->next = vm_space_head;
    vm_space_head = space;
    return space;
}


/* Drop a reference to the address space and destroy it when refcount hits 0. */
void vm_space_put(vm_space_t *space)
{
    if (space == NULL || space->refcnt == 0) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_space_put NULL space");
        KERNEL_ASSERT_MSG(space == NULL || space->refcnt > 0,
                          "vm_space_put zero refcnt");
        return;
    }
    KERNEL_ASSERT(space->refcnt > 0);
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
static size_t vm_total_resident_count;

// Free VM pages live in the free list
static vm_page_record_t *vm_page_free_list;

/* Lazily initialize the vm_page_record slab. */
static void vm_page_pool_init(void)
{
    KERNEL_ASSERT(CONFIG_VM_MAX_TRACKED_PAGES > 0);
    if (vm_page_pool_ready) {
        return;
    }
    vm_page_pool_ready = 1;
    vm_page_free_list = NULL;
    for (int i = CONFIG_VM_MAX_TRACKED_PAGES - 1; i >= 0; --i) {
        vm_page_pool[i].space = NULL;
        vm_page_pool[i].va = 0;
        vm_page_pool[i].kva = 0;
        vm_page_pool[i].swap_slot = -1;
        vm_page_pool[i].flags = 0;
        list_init(&vm_page_pool[i].fifo_node);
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
    KERNEL_ASSERT(rec != NULL);

    // Initialize the record
    memset(rec, 0, sizeof(*rec));
    rec->swap_slot = -1;
    list_init(&rec->fifo_node);
    return rec;
}

/* Return a record back to the free list. */
static void vm_free_record(vm_page_record_t *rec)
{
    if (rec == NULL) {
        KERNEL_ASSERT_MSG(rec != NULL, "vm_free_record NULL");
        return;
    }
    rec->space = NULL;
    rec->va = 0;
    rec->kva = 0;
    rec->swap_slot = -1;
    rec->flags = 0;
    list_init(&rec->fifo_node);
    rec->next = vm_page_free_list;
    vm_page_free_list = rec;
}

/* Insert a record into the owning space's FIFO and bump resident counters. */
static void vm_fifo_attach(vm_page_record_t *rec)
{
    if (rec == NULL) {
        KERNEL_ASSERT_MSG(rec != NULL, "vm_fifo_attach NULL record");
        return;
    }
    if (rec->flags & VM_PAGE_FLAG_RESIDENT) {
        return;
    }
    KERNEL_ASSERT(rec->space != NULL);
    KERNEL_ASSERT(rec->space->resident_limit > 0);
    KERNEL_ASSERT(rec->kva != 0);
    list_add_tail(&rec->fifo_node, &rec->space->resident_fifo);
    rec->flags |= VM_PAGE_FLAG_RESIDENT;
    rec->space->resident_pages++;
    vm_total_resident_count++;
    KERNEL_ASSERT_MSG(rec->space->resident_pages <= rec->space->resident_limit,
                      "vm_fifo_attach exceeded per-space resident budget");
}

/* Remove a record from its FIFO and update counters. */
static void vm_fifo_detach(vm_page_record_t *rec)
{
    if (rec == NULL) {
        KERNEL_ASSERT_MSG(rec != NULL, "vm_fifo_detach NULL record");
        return;
    }
    if (!(rec->flags & VM_PAGE_FLAG_RESIDENT)) {
        return;
    }
    KERNEL_ASSERT(rec->space != NULL);
    list_del(&rec->fifo_node);
    list_init(&rec->fifo_node);
    rec->flags &= ~VM_PAGE_FLAG_RESIDENT;
    if (rec->space->resident_pages > 0) {
        rec->space->resident_pages--;
    }
    if (vm_total_resident_count > 0) {
        vm_total_resident_count--;
    }
}

/* Walk the per-space FIFO and return the first evictable record. */
static vm_page_record_t *vm_fifo_pick(vm_space_t *space)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_fifo_pick NULL space");
        return NULL;
    }
    if (list_empty(&space->resident_fifo)) {
        return NULL;
    }
    list_node_t *node = space->resident_fifo.next;
    while (node != &space->resident_fifo) {
        vm_page_record_t *rec =
            list_entry(node, vm_page_record_t, fifo_node);
        if (!(rec->flags & VM_PAGE_FLAG_PINNED)) {
            return rec;
        }
        node = node->next;
    }
    return NULL;
}

/* Locate the tracking record for a canonical VA if it exists. */
static vm_page_record_t *vm_track_find_locked(vm_space_t *space, uintptr_t va)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_find_locked NULL space");
        return NULL;
    }
    KERNEL_ASSERT(space->pgdir_pa != 0);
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

/* Remove one record from the tracking list (without touching metadata). */
static vm_page_record_t *vm_track_unlink(vm_space_t *space, uintptr_t aligned)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_unlink NULL space");
        return NULL;
    }
    vm_page_record_t **cur = &space->page_list;
    while (*cur != NULL) {
        vm_page_record_t *rec = *cur;
        if (rec->va == aligned) {
            *cur = rec->next;
            rec->next = NULL;
            return rec;
        }
        cur = &rec->next;
    }
    return NULL;
}

/* Create/update a tracking record whenever a new page frame is allocated. */
int vm_track_page_alloc(vm_space_t *space, uintptr_t va, uintptr_t kva)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_page_alloc NULL space");
        return 0;
    }
    KERNEL_ASSERT(kva != 0);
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
    KERNEL_ASSERT(rec->space == space);
    rec->kva = kva;
    rec->swap_slot = -1;
    rec->flags &= ~VM_PAGE_FLAG_PINNED;

    vm_fifo_attach(rec);
    return 0;
}

/* Forget one VPN (either after freeing the page or when exiting the process). */
void vm_track_forget(vm_space_t *space, uintptr_t va)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_forget NULL space");
        return;
    }
    uintptr_t aligned = ROUNDDOWN(va, PAGE_SIZE);
    vm_page_record_t *rec = vm_track_unlink(space, aligned);
    if (rec == NULL) {
        return;
    }
    KERNEL_ASSERT(rec->space == space);
    vm_fifo_detach(rec);
    if (rec->swap_slot >= 0) {
        swap_slot_free(rec->swap_slot);
        if (space->swapped_pages > 0) {
            space->swapped_pages--;
        }
        rec->swap_slot = -1;
    }
    vm_free_record(rec);
}

int vm_track_extract_page(vm_space_t *space, uintptr_t va, uintptr_t *out_kva)
{
    if (space == NULL || out_kva == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_extract_page NULL space");
        KERNEL_ASSERT_MSG(out_kva != NULL, "vm_track_extract_page NULL out_kva");
        return -1;
    }
    uintptr_t aligned = ROUNDDOWN(va, PAGE_SIZE);
    vm_page_record_t *rec = vm_track_unlink(space, aligned);
    if (rec == NULL) {
        return -1;
    }
    if (!(rec->flags & VM_PAGE_FLAG_RESIDENT) ||
        rec->kva == 0 ||
        rec->swap_slot >= 0) {
        /* Put the record back and abort. */
        rec->next = space->page_list;
        space->page_list = rec;
        return -1;
    }
    vm_fifo_detach(rec);
    uintptr_t kva = rec->kva;
    rec->kva = 0;
    rec->space = NULL;
    vm_free_record(rec);
    *out_kva = kva;
    return 0;
}

/* Drop every tracking record associated with an address space. */
void vm_track_forget_all(vm_space_t *space)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_track_forget_all NULL space");
        return;
    }
    vm_page_record_t *cur = space->page_list;
    while (cur != NULL) {
        vm_page_record_t *next = cur->next;
        KERNEL_ASSERT(cur->space == space);
        vm_fifo_detach(cur);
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
    list_init(&space->resident_fifo);
}

size_t vm_resident_pages(void)
{
    return vm_total_resident_count;
}

/*=====================================================================*/
// Swap Relevant
/*=====================================================================*/

/* Write one resident page belonging to @space to swap and free its frame. */
static int vm_swap_out_space_page(vm_space_t *space)
{
    if (space == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_swap_out_space_page NULL space");
        return -1;
    }
    vm_page_record_t *victim = vm_fifo_pick(space);
    if (victim == NULL) {
        KERNEL_ASSERT_MSG(victim != NULL,
                          "vm_swap_out_space_page no victim");
        return -1;
    }
    KERNEL_ASSERT(victim->space != NULL);
    KERNEL_ASSERT(victim->space->pgdir_pa != 0);
    KERNEL_ASSERT((victim->va & (PAGE_SIZE - 1)) == 0);

    uintptr_t pgdir_kva = (uintptr_t)pa2kva(victim->space->pgdir_pa);
    PTE *pte = get_user_pte(pgdir_kva, victim->va, 0);
    if (pte == NULL) {
        KERNEL_ASSERT_MSG(pte != NULL, "vm_swap_out_space_page NULL pte");
        return -1;
    }
    if (!get_attribute(*pte, _PAGE_PRESENT)) {
        KERNEL_ASSERT_MSG(get_attribute(*pte, _PAGE_PRESENT),
                          "vm_swap_out_space_page non-present pte");
        return -1;
    }

    // Allocate a free slot
    int slot = swap_slot_alloc();
    if (slot < 0) {
        DEBUG_LOG("swap",
                  "vm_swap_out_space_page: no swap slot available\n");
        return -1;
    }

    // Write page to SD slot
    KERNEL_ASSERT(victim->kva != 0);
    if (vm_write_slot(slot, victim->kva) != 0) {
        swap_slot_free(slot);
        return -1;
    }

    // Document in records
    victim->swap_slot = slot;
    victim->space->swapped_pages++;

    // Free this page in physical mem
    vm_fifo_detach(victim);
    freePage(victim->kva);
    victim->kva = 0;

    // Modify corresponding PTE, mark PAGE_SOFT to indicate swapped
    PTE entry = 0;
    set_pfn(&entry, (uint64_t)slot);
    set_attribute(&entry, _PAGE_SOFT | _PAGE_USER);
    *pte = entry;

    local_flush_tlb_page(victim->va);
    return 0;
}

/* Keep evicting from @space until it falls under its resident budget. */
int vm_ensure_space_budget(vm_space_t *space)
{
    if (space == NULL) {
        /* Kernel mappings and shared pgdirs skip user budgets. */
        return 0;
    }
    KERNEL_ASSERT(space->resident_limit > 0);
    while (space->resident_pages >= space->resident_limit) {
        if (vm_swap_out_space_page(space) != 0) {
            DEBUG_LOG("swap",
                      "vm_ensure_space_budget: eviction failed pgdir=0x%lx\n",
                      space->pgdir_pa);
            return -1;
        }
    }
    return 0;
}

/* Handle faults on swapped-out PTEs: bring the data back into RAM. */
int vm_swap_in_page(vm_space_t *space, uintptr_t va, PTE *pte)
{
    if (space == NULL || pte == NULL) {
        KERNEL_ASSERT_MSG(space != NULL, "vm_swap_in_page NULL space");
        KERNEL_ASSERT_MSG(pte != NULL, "vm_swap_in_page NULL pte");
        return -1;
    }
    KERNEL_ASSERT(space->pgdir_pa != 0);
    vm_page_record_t *rec = vm_track_find(space, va);
    if (rec == NULL || rec->swap_slot < 0) {
        DEBUG_LOG("swap", "vm_swap_in_page: missing swap record va=0x%lx\n", va);
        return -1;
    }
    KERNEL_ASSERT(rec->space == space);
    KERNEL_ASSERT(rec->swap_slot >= 0);

    // Swap out pages to make room
    if (vm_ensure_space_budget(space) != 0) {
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

    // Add the record back to the per-space FIFO
    vm_fifo_attach(rec);

    // Set corresponding PTE
    PTE entry = 0;
    set_pfn(&entry, kva2pa(new_page) >> NORMAL_PAGE_SHIFT);
    set_attribute(&entry,
                  _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                      _PAGE_EXEC | _PAGE_USER | _PAGE_ACCESSED | _PAGE_DIRTY);
    *pte = entry;

    uintptr_t flush_va = ROUNDDOWN(va, PAGE_SIZE);
    local_flush_tlb_page(flush_va);
    return 0;
}
