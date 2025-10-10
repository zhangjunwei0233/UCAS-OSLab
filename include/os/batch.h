#ifndef __INCLUDE_OS_BATCH_H__
#define __INCLUDE_OS_BATCH_H__

#include "task.h"

#define BOOT_INFO_BATCH_OFFSET_OFFSET (SECTOR_SIZE - 24)
#define BOOT_INFO_BATCH_SIZE_OFFSET   (SECTOR_SIZE - 20)

#define BATCH_FILE_SECTOR_COUNT 1
#define BATCH_FILE_MAX_APPS     8

#define BATCH_PIPE_PHYS_ADDR    0x54000000UL
#define BATCH_PIPE_CAPACITY     64

typedef struct {
    uint8_t app_count;
    char    app_names[BATCH_FILE_MAX_APPS][TASK_NAME_LEN];
    uint8_t last_valid;
    uint8_t reserved[3];
    int32_t last_result;
} batch_file_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(batch_file_t) <= SECTOR_SIZE,
               "batch file descriptor exceeds reserved sector size");
#endif

#endif
