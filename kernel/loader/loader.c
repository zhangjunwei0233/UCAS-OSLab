#include <os/task.h>
#include <os/string.h>
#include <type.h>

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
    /*
     * TODO [P4-task1 cont.]:
     *   Rework the loader to map user virtual pages and copy the ELF
     *   segments into the allocated physical memory via the new MM APIs.
     *   For the initial VM bring-up we only need the entry address, so
     *   defer the actual data transfer until the user address spaces are
     *   ready.
     */
    return info->entry;
}
