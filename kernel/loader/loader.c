#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>

static uint8_t sector_buf[SECTOR_SIZE];

uint64_t load_task_img(const char *taskname)
{
    int idx = -1;
    for (int i = 0; i < task_num; ++i) {
        if (strcmp(tasks[i].name, taskname) == 0) {
            idx = i;
            break;
        }
    }

    if (idx < 0) {
        return 0;
    }

    task_info_t *info = &tasks[idx];
    uint32_t sector = info->offset / SECTOR_SIZE;
    uint32_t sector_offset = info->offset % SECTOR_SIZE;
    uint32_t remaining = info->filesz;
    uint64_t dest = info->entry;

    if (remaining > 0) {
        if (sector_offset != 0) {
            bios_sd_read((unsigned)(uintptr_t)sector_buf, 1, sector);
            uint32_t chunk = SECTOR_SIZE - sector_offset;
            if (chunk > remaining) {
                chunk = remaining;
            }
            memcpy((void *)dest, sector_buf + sector_offset, chunk);
            dest += chunk;
            remaining -= chunk;
            sector += 1;
        }

        if (remaining >= SECTOR_SIZE) {
            uint32_t full_blocks = remaining / SECTOR_SIZE;
            bios_sd_read((unsigned)(uintptr_t)dest, full_blocks, sector);
            dest += (uint64_t)full_blocks * SECTOR_SIZE;
            remaining -= full_blocks * SECTOR_SIZE;
            sector += full_blocks;
        }

        if (remaining > 0) {
            bios_sd_read((unsigned)(uintptr_t)sector_buf, 1, sector);
            memcpy((void *)dest, sector_buf, remaining);
        }
    }

    if (info->memsz > info->filesz) {
        memset((void *)(info->entry + info->filesz), 0, info->memsz - info->filesz);
    }

    asm volatile("fence.i" ::: "memory");

    return info->entry;
}
