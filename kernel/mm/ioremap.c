#include "os/debug_log.h"
#include <assert.h>
#include <os/ioremap.h>
#include <os/mm.h>
#include <pgtable.h>
#include <type.h>
#include <os/assert_utils.h>

// maybe you can map it to IO_ADDR_START ?
static uintptr_t io_base = IO_ADDR_START;

void *ioremap(unsigned long phys_addr, unsigned long size)
{
    // [p5-task1] map one specific physical region to virtul address
    KERNEL_ASSERT_MSG(size != 0, "ioremap: size equals zero");

    // Round to page aligned
    uintptr_t pa_aligned = ROUNDDOWN(phys_addr, NORMAL_PAGE_SIZE);
    uintptr_t offset = phys_addr - pa_aligned;
    size += offset;
    size = ROUND(size, NORMAL_PAGE_SIZE);

    io_base = ROUND(io_base, NORMAL_PAGE_SIZE);
    uintptr_t va_base = io_base;

    PTE *pgdir = (PTE *)pa2kva(PGDIR_PA);
    uintptr_t curr_pa = pa_aligned;
    uintptr_t curr_va = va_base;
    size_t remaining = size;

    while (remaining > 0) {
        // Allocate kernel page
        PTE *pte = get_user_pte((uintptr_t)pgdir, curr_va, 1);
        KERNEL_ASSERT_MSG(pte != NULL, "ioremap: Fail to allocated page for device.");
        *pte = 0;
        set_pfn(pte, curr_pa >> NORMAL_PAGE_SHIFT);
        set_attribute(pte, _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                              _PAGE_GLOBAL | _PAGE_ACCESSED | _PAGE_DIRTY);

        curr_pa += NORMAL_PAGE_SIZE;
        curr_va += NORMAL_PAGE_SIZE;
        remaining -= NORMAL_PAGE_SIZE;
    }

    io_base = curr_va;
    local_flush_tlb_all();

    return (void *)(va_base + offset);
}

void iounmap(void *io_addr)
{
    // [p5-task1] a very naive iounmap() is OK
    // maybe no one would call this function?
}
