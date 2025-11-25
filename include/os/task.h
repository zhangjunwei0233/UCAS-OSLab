#ifndef __INCLUDE_TASK_H__
#define __INCLUDE_TASK_H__

#ifdef BUILD_ON_HOST
#include <stdint.h>
#else
#include <type.h>
#endif

#define TASK_MEM_BASE    0x52000000
#define TASK_MAXNUM      20
#define TASK_SIZE        0x10000

#define SECTOR_SIZE 512
#define NBYTES2SEC(nbytes) (((nbytes) / SECTOR_SIZE) + ((nbytes) % SECTOR_SIZE != 0))

#define TASK_NAME_LEN    32

#define BOOT_BLOCK_BASE                    0x50200000UL
#define BOOT_INFO_APPINFO_OFFSET_OFFSET    (SECTOR_SIZE - 16)
#define BOOT_INFO_APPINFO_SIZE_OFFSET      (SECTOR_SIZE - 12)
#define BOOT_INFO_OS_SIZE_OFFSET           (SECTOR_SIZE - 4)
#define BOOT_INFO_TASKNUM_OFFSET           (SECTOR_SIZE - 6)
#define BOOT_INFO_ADDR(off)                (BOOT_BLOCK_BASE + (off))

typedef struct {
    char     name[TASK_NAME_LEN];
    uint32_t offset;   /* byte offset in image */
    uint32_t filesz;   /* bytes to copy from image */
    uint32_t memsz;    /* total bytes expected in memory (zero-fill remainder) */
    uint64_t entry;    /* ELF entry virtual address */
} task_info_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(task_info_t) == 56, "task_info_t layout mismatch");
#endif

extern task_info_t tasks[TASK_MAXNUM];
extern short task_num;

#endif
