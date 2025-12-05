#ifndef __OS_VMSPACE_H__
#define __OS_VMSPACE_H__

#include <type.h>
#include <os/list.h>

struct vm_space;

/*
 * Per-page metadata tracked by the swap subsystem.
 *
 * Each user VPN that has been mapped at least once
 * gets a record so we know where the page currently lives.
 */
typedef struct vm_page_record
{
    struct vm_space *space;      // owning address space
    uintptr_t va;                // canonical VA (page-aligned)
    uintptr_t kva;               // current kernel VA if resident, 0 if swapped
    int32_t swap_slot;           // SD slot backing the page, -1 when unused
    uint32_t flags;              // VM_PAGE_FLAG_*
    list_node_t lru_node;        // hook into global LRU queue
    struct vm_page_record *next;
} vm_page_record_t;

/*
 * One vm_space_t exists per unique pgdir.
 *
 * Threads share the same instance via refcounting so
 * the swapper can reason about the entire address space.
 */
typedef struct vm_space
{
    uintptr_t pgdir_pa;          // root page table
    vm_page_record_t *page_list; // head of the tracking list
    size_t resident_pages;       // count of frames currently in RAM
    size_t swapped_pages;        // count of pages living on SD
    uint32_t refcnt;             // number of PCBs referencing this space
    struct vm_space *next;
} vm_space_t;

#define VM_PAGE_FLAG_RESIDENT (1u << 0) // page currently has a physical frame
#define VM_PAGE_FLAG_PINNED   (1u << 1) // temporarily unevictable (future use)

#ifndef CONFIG_VM_RESIDENT_LIMIT
#define CONFIG_VM_RESIDENT_LIMIT 2048  // max simultaneously resident user pages
#endif

#ifndef CONFIG_SWAP_SLOT_PAGES
#define CONFIG_SWAP_SLOT_PAGES 1024   // total slots reserved on SD
#endif

#ifndef CONFIG_VM_MAX_TRACKED_PAGES
#define CONFIG_VM_MAX_TRACKED_PAGES (CONFIG_SWAP_SLOT_PAGES * 2)
#endif

#endif /* __OS_VMSPACE_H__ */
