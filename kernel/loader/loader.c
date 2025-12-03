#include <os/kernel.h>
#include <os/mm.h>
#include <os/string.h>
#include <os/task.h>
#include <pgtable.h>
#include <os/debug_log.h>
#include <type.h>

#define SD_MAX_SECTORS 64
#define SD_BUF_SIZE    (SECTOR_SIZE * SD_MAX_SECTORS)

static uint8_t sd_chunk_buf[SD_BUF_SIZE] __attribute__((aligned(64)));

static inline size_t min_size(size_t a, size_t b)
{
    return a < b ? a : b;
}

static task_info_t *lookup_task(const char *taskname)
{
    if (taskname == NULL) {
        return NULL;
    }

    for (int i = 0; i < task_num; ++i) {
        tasks[i].name[TASK_NAME_LEN - 1] = '\0';
        if (strcmp(tasks[i].name, taskname) == 0) {
            return &tasks[i];
        }
    }

    return NULL;
}

static void zero_user_range(uintptr_t pgdir, uintptr_t start, size_t len)
{
    size_t cleared = 0;
    while (cleared < len) {
        uintptr_t va = start + cleared;
        uintptr_t kva = alloc_page_helper(va, pgdir);
        if (kva == 0) {
            DEBUG_LOG("loader", "zero_user_range: alloc fail va=0x%lx len=%lu\n",
                      va, len);
            return;
        }
        size_t offset = va & (PAGE_SIZE - 1);
        size_t chunk = len - cleared;
        size_t room = PAGE_SIZE - offset;
        if (chunk > room) {
            chunk = room;
        }
        memset((void *)(kva + offset), 0, chunk);
        cleared += chunk;
    }
}

static int copy_image_to_user(task_info_t *info, uintptr_t pgdir)
{
    if (info == NULL || pgdir == 0) {
        DEBUG_LOG("loader", "copy_image_to_user invalid args info=%p pgdir=0x%lx\n",
                  info, pgdir);
        return -1;
    }

    uint32_t total_mem = info->memsz;
    if (total_mem < info->filesz) {
        total_mem = info->filesz;
    }

    if (total_mem == 0) {
        DEBUG_LOG("loader", "copy_image_to_user zero length task=%s\n",
                  info->name);
        return -1;
    }

    // Allocate memory
    uintptr_t start = info->entry;
    uintptr_t end = info->entry + (uintptr_t)total_mem;
    uintptr_t va = ROUNDDOWN(start, PAGE_SIZE);
    uintptr_t va_end = ROUND(end, PAGE_SIZE);
    for (; va < va_end; va += PAGE_SIZE) {
        if (alloc_page_helper(va, pgdir) == 0) {
            DEBUG_LOG("loader", "copy_image_to_user alloc page fail va=0x%lx task=%s\n",
                      va, info->name);
            return -1;
        }
    }

    // Write image into allocated memory
    size_t remaining = info->filesz;
    size_t written = 0;
    uint32_t file_offset = info->offset;

    while (remaining > 0) {
        size_t chunk = remaining;
        if (chunk > SD_BUF_SIZE - SECTOR_SIZE) {
            chunk = SD_BUF_SIZE - SECTOR_SIZE;
        }
        uint32_t sector = file_offset / SECTOR_SIZE;
        uint32_t sector_offset = file_offset % SECTOR_SIZE;
        size_t read_bytes = chunk + sector_offset;
        uint32_t sector_cnt = NBYTES2SEC(read_bytes);
        if (sector_cnt == 0) {
            sector_cnt = 1;
        }
        bios_sd_read((unsigned)(uintptr_t)sd_chunk_buf, sector_cnt, sector);
        size_t bytes_ready = sector_cnt * SECTOR_SIZE;
        if (bytes_ready <= sector_offset) {
            DEBUG_LOG("loader", "copy_image_to_user bad sd read task=%s sector=%u\n",
                      info->name, sector);
            return -1;
        }
        size_t data_bytes = bytes_ready - sector_offset;
        if (data_bytes > remaining) {
            data_bytes = remaining;
        }

        size_t buf_pos = 0;
        while (buf_pos < data_bytes) {
            uintptr_t dst_va = info->entry + written;
            uintptr_t kva = alloc_page_helper(dst_va, pgdir);
            if (kva == 0) {
                DEBUG_LOG("loader", "copy_image_to_user alloc leaf fail va=0x%lx task=%s\n",
                          dst_va, info->name);
                return -1;
            }
            size_t page_offset = dst_va & (PAGE_SIZE - 1);
            size_t copy_len = data_bytes - buf_pos;
            size_t room = PAGE_SIZE - page_offset;
            if (copy_len > room) {
                copy_len = room;
            }
            memcpy((void *)(kva + page_offset),
                   sd_chunk_buf + sector_offset + buf_pos, copy_len);

            buf_pos += copy_len;
            written += copy_len;
            remaining -= copy_len;
            file_offset += copy_len;
        }
    }

    if (total_mem > info->filesz) {
        zero_user_range(pgdir, info->entry + info->filesz,
                        total_mem - info->filesz);
    }

    local_flush_icache_all();
    return 0;
}

int load_task_img(const char *taskname, uintptr_t pgdir, uint64_t *entry_out)
{
    task_info_t *info = lookup_task(taskname);
    if (info == NULL || pgdir == 0) {
        DEBUG_LOG("loader", "load_task_img failed lookup task=%s pgdir=0x%lx\n",
                  taskname ? taskname : "<null>", pgdir);
        return -1;
    }

    if (entry_out != NULL) {
        *entry_out = info->entry;
    }

    int ret = copy_image_to_user(info, pgdir);
    return ret;
}
