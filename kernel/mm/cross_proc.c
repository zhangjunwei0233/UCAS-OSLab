#include <os/cross_proc.h>
#include <os/string.h>
#include <os/debug_log.h>

/*
 * Copy data into the area pointed by another process's va
 *
 * This funciton is used when the current process does not share
 * the save VM mapping on @dst_va with the target process.
 * We have to translate @dst_va into kva before copying anything.
 */
int user_memcpy_to_pgdir(uintptr_t pgdir, uintptr_t dst_va,
                                const void *src, size_t len)
{
    size_t copied = 0;
    while (copied < len) {
        uintptr_t va = dst_va + copied;
        // Translate private dst_va into shared kva
        uintptr_t kva = alloc_page_helper(va, pgdir);
        if (kva == 0) {
            DEBUG_LOG("uaccess", "user_memcpy_to_pgdir alloc failed va=0x%lx len=%lu\n",
                      va, len);
            return -1;
        }
        size_t page_offset = va & (PAGE_SIZE - 1);
        size_t chunk = len - copied;
        size_t room = PAGE_SIZE - page_offset;
        if (chunk > room) {
            chunk = room;
        }
        memcpy((void *)(kva + page_offset),
               (const uint8_t *)src + copied, chunk);
        copied += chunk;
    }
    return 0;
}
