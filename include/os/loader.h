#ifndef __INCLUDE_LOADER_H__
#define __INCLUDE_LOADER_H__

#include <type.h>

int load_task_img(const char *taskname, uintptr_t pgdir, uint64_t *entry_out);

#endif
