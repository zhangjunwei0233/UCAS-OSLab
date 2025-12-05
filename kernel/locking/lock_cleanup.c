#include <os/assert_utils.h>
#include <os/lock_internal.h>
#include <os/lock.h>
#include <os/pipe.h>
#include <os/sched.h>

#include "lock_module.h"

int lock_detach_blocked_task(pcb_t *task)
{
    if (task == NULL) {
        KERNEL_ASSERT_MSG(task != NULL, "lock_detach_blocked_task NULL task");
        return 0;
    }
    if (mutex_detach_blocked(task)) {
        return 1;
    }
    if (barrier_detach_blocked(task)) {
        return 1;
    }
    if (condition_detach_blocked(task)) {
        return 1;
    }
    if (semaphore_detach_blocked(task)) {
        return 1;
    }
    if (mailbox_detach_blocked(task, 1)) {
        return 1;
    }
    if (mailbox_detach_blocked(task, 0)) {
        return 1;
    }
    if (pipe_detach_blocked_task(task)) {
        return 1;
    }
    return 0;
}

void lock_release_dead_owner(pcb_t *task)
{
    if (task == NULL || task->pid <= 0) {
        KERNEL_ASSERT_MSG(task != NULL, "lock_release_dead_owner NULL task");
        KERNEL_ASSERT_MSG(task == NULL || task->pid > 0, "lock_release_dead_owner invalid pid");
        return;
    }

    do_mutex_release_owner(task->pid);
    semaphore_release_dead_owner(task);
    mailbox_release_dead_owner(task);
    pipe_release_dead_owner(task);
}
