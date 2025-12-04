#include <os/mm.h>
#include <os/string.h>
#include <os/debug_log.h>
#include <os/vm_manager.h>

/*==========================================================*/
// Physical Memory allocation/recollection
/*==========================================================*/

// Use a List to chain freed pages
typedef struct free_page
{
    struct free_page *next;
} free_page_t;

// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;
static free_page_t *free_page_list = NULL;

/*
 * Allocate @numPage number of pages, return the vaddr of the start
 */
ptr_t allocPage(int numPage)
{
    if (numPage <= 0) {
        DEBUG_LOG("mm", "allocPage invalid request: %d pages\n", numPage);
        return 0;
    }

    if (numPage == 1 && free_page_list != NULL) {
        ptr_t ret = (ptr_t)free_page_list;
        free_page_list = free_page_list->next;
        memset((void *)ret, 0, PAGE_SIZE);
        return ret;
    }

    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    kernMemCurr = ret + numPage * PAGE_SIZE;
    memset((void *)ret, 0, (size_t)numPage * PAGE_SIZE);
    return ret;
}

// NOTE: Only need for S-core to alloc 2MB large page
#ifdef S_CORE
static ptr_t largePageMemCurr = LARGE_PAGE_FREEMEM;
ptr_t allocLargePage(int numPage)
{
    // align LARGE_PAGE_SIZE
    ptr_t ret = ROUND(largePageMemCurr, LARGE_PAGE_SIZE);
    largePageMemCurr = ret + numPage * LARGE_PAGE_SIZE;
    return ret;    
}
#endif

/*
 * Free the Page pointed by vaddr @baseAddr
 */
void freePage(ptr_t baseAddr)
{
    if (baseAddr == 0) {
        return;
    }
    ptr_t addr = ROUNDDOWN(baseAddr, PAGE_SIZE);

    // Insert back to free_page_list
    free_page_t *node = (free_page_t *)addr;
    node->next = free_page_list;
    free_page_list = node;
}

/*
 * Allocate @size * sizeof(long) space and return the vaddr
 */
void *kmalloc(size_t size)
{
    if (size == 0) {
        return NULL;
    }

    size = ROUND(size, sizeof(long));
    ptr_t ret = ROUND(kernMemCurr, sizeof(long));
    kernMemCurr = ret + size;
    return (void *)ret;
}

/*==========================================================*/
// Page Table Creation/Locating/Release
/*==========================================================*/

/*
 * this is used for mapping kernel virtual address into user page table
 * For user processes to correctly run in kernel space
 */
void share_pgtable(uintptr_t dest_pgdir, uintptr_t src_pgdir)
{
    if (dest_pgdir == 0 || src_pgdir == 0) {
        DEBUG_LOG("mm", "share_pgtable invalid dest=0x%lx src=0x%lx\n",
                  dest_pgdir, src_pgdir);
        return;
    }
    memcpy((void *)dest_pgdir, (void *)src_pgdir, PAGE_SIZE);
    /* Strip any low-half kernel aliases so new user spaces start clean. */
    PTE *dest = (PTE *)dest_pgdir;
    uint64_t user_mask = 1ull << (PPN_BITS - 1);
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        if ((uint64_t)i & user_mask) {
            continue;  // keep kernel half
        }
        dest[i] = 0;
    }
}

/*
 * Create/Locate a user VA's PTE
 *
 * This funtion only Locates/Create the PTE of the user VA,
 * it does NOT setup this PTE (doesn't map this VA to any
 * physical Page Frame).
 */
PTE *get_user_pte(uintptr_t pgdir, uintptr_t va, int create)
{
    if (pgdir == 0) {
        return NULL;
    }

    // Parse VPN
    PTE *pgdir_base = (PTE *)pgdir;
    uint64_t vpn2 = (va & VA_MASK) >>
                    (NORMAL_PAGE_SHIFT + PPN_BITS + PPN_BITS);
    uint64_t vpn1 = (va >> (NORMAL_PAGE_SHIFT + PPN_BITS)) &
                    (NUM_PTE_ENTRY - 1);
    uint64_t vpn0 = (va >> NORMAL_PAGE_SHIFT) & (NUM_PTE_ENTRY - 1);

    // Try to locate pmd, create one if missing
    if (pgdir_base[vpn2] == 0) {
        if (!create) {
            return NULL;
        }
        ptr_t new_pmd = allocPage(1);
        if (new_pmd == 0) {
            DEBUG_LOG("mm", "get_user_pte: failed to alloc L2 for va=0x%lx\n", va);
            return NULL;
        }
        set_pfn(&pgdir_base[vpn2], kva2pa(new_pmd) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pgdir_base[vpn2], _PAGE_PRESENT);
    }
    PTE *pmd = (PTE *)pa2kva(get_pa(pgdir_base[vpn2]));

    // Try to locate pte, create one if missing
    if (pmd[vpn1] == 0) {
        if (!create) {
            return NULL;
        }
        ptr_t new_pte = allocPage(1);
        if (new_pte == 0) {
            DEBUG_LOG("mm", "get_user_pte: failed to alloc L3 for va=0x%lx\n", va);
            return NULL;
        }
        set_pfn(&pmd[vpn1], kva2pa(new_pte) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pmd[vpn1], _PAGE_PRESENT);
    }
    PTE *pte = (PTE *)pa2kva(get_pa(pmd[vpn1]));

    return &pte[vpn0];
}

/* allocate physical page for `va`, mapping it into `pgdir`,
   return the kernel virtual address for the page
   */
uintptr_t alloc_page_helper(uintptr_t va, uintptr_t pgdir)
{
    if (pgdir == 0) {
        return 0;
    }

    PTE *pte = get_user_pte(pgdir, va, 1);
    if (pte == NULL) {
        return 0;
    }

    if (*pte != 0) {  // PTE contains info
        if (get_attribute(*pte, _PAGE_PRESENT)) {  // Page already present
            return pa2kva(get_pa(*pte));
        }
        // Swapped out page; caller should handle fault path.
        return 0;
    }

    if (vm_ensure_page_budget() != 0) {
        DEBUG_LOG("mm", "alloc_page_helper: no resident budget for va=0x%lx\n",
                  va);
        return 0;
    }

    // Allocate physical memory and setup PTE
    ptr_t new_page = allocPage(1);
    if (new_page == 0) {
        DEBUG_LOG("mm", "alloc_page_helper: failed to alloc leaf page for va=0x%lx\n", va);
        return 0;
    }

    set_pfn(pte, kva2pa(new_page) >> NORMAL_PAGE_SHIFT);
    set_attribute(pte,
                  _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC |
                      _PAGE_USER | _PAGE_ACCESSED | _PAGE_DIRTY);

    // Track this allocation
    vm_space_t *space = vm_space_lookup(kva2pa(pgdir));
    if (space != NULL) {
        vm_track_page_alloc(space, ROUNDDOWN(va, PAGE_SIZE), new_page);
    }

    return new_page;
}


void unmap_user_page(PTE *pgdir, uintptr_t va)
{
    uint64_t vpn2 = (va & VA_MASK) >>
                    (NORMAL_PAGE_SHIFT + PPN_BITS + PPN_BITS);
    uint64_t vpn1 = (va >> (NORMAL_PAGE_SHIFT + PPN_BITS)) &
                    (NUM_PTE_ENTRY - 1);
    uint64_t vpn0 = (va >> NORMAL_PAGE_SHIFT) & (NUM_PTE_ENTRY - 1);

    if (pgdir[vpn2] == 0) {
        return;
    }
    PTE *pmd = (PTE *)pa2kva(get_pa(pgdir[vpn2]));
    if (pmd[vpn1] == 0) {
        return;
    }
    if (get_attribute(pmd[vpn1], _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)) {
        return;
    }
    PTE *pte = (PTE *)pa2kva(get_pa(pmd[vpn1]));
    if (pte[vpn0] == 0) {
        return;
    }

    // Untrack the mapping and free the page
    uintptr_t kva = (uintptr_t)pa2kva(get_pa(pte[vpn0]));
    vm_space_t *space = vm_space_lookup(kva2pa((uintptr_t)pgdir));
    if (space != NULL) {
        vm_track_forget(space, va);
    }
    freePage(kva);
    pte[vpn0] = 0;
}

uintptr_t shm_page_get(int key)
{
    // TODO [P4-task4] shm_page_get:
    (void)key;
    return 0;
}

void shm_page_dt(uintptr_t addr)
{
    // TODO [P4-task4] shm_page_dt:
}
