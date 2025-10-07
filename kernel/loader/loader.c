#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>

uint64_t load_task_img(int taskid)
{
    /**
     * TODO:
     * 1. [p1-task3] load task from image via task id, and return its entrypoint
     * 2. [p1-task4] load task via task name, thus the arg should be 'char *taskname'
     */
    // User program starts at 0x52000000, and each takes space 0x10000 (defined in Makefile)
    // Each program is padded to 15 sectors (defined in createimage.c)
    uint64_t mem_start_loc = 0x52000000 + 0x10000 * taskid;
    bios_sd_read(mem_start_loc, 15, 1 + 15 * (taskid + 1));

    // The entry of each user program is just its start
    return mem_start_loc;
}
