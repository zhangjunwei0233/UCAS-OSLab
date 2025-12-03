#include <os/sched.h>
#include <os/mm.h>
#include <os/debug_log.h>

#include "sched_internal.h"

static uint64_t __all_cpu_mask_internal(void)
{
    if (NR_CPUS >= 64) {
        return ~0ULL;
    }
    return (1UL << NR_CPUS) - 1;
}

static uint64_t sched_filter_mask(uint64_t mask)
{
    return mask & __all_cpu_mask_internal();
}

// Get default mask
uint64_t sched_all_cpu_mask(void)
{
    return __all_cpu_mask_internal();
}

// Get current core's mask
uint64_t sched_cpu_bit(uint64_t hart)
{
    if (hart >= 64) {
        return 0;
    }
    return (1UL << hart);
}

// Syscall handlers
int do_set_affinity(pid_t pid, uint64_t mask)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target) ||
        target->status == TASK_EXITED) {
        DEBUG_LOG("affinity", "set_affinity invalid pid=%d\n", pid);
        return -1;
    }

    uint64_t filtered = sched_filter_mask(mask);
    if (filtered == 0) {
        DEBUG_LOG("affinity", "set_affinity zero mask pid=%d mask=0x%lx\n",
                  pid, mask);
        return -1;
    }

    target->affinity_mask = filtered;

    if (target == current_running) {
        uint64_t hart_bit = sched_cpu_bit(get_current_cpu_id());
        if (hart_bit != 0 && (filtered & hart_bit) == 0) {
            do_scheduler();
        }
    }

    return 0;
}

long do_get_affinity(pid_t pid)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target) ||
        target->status == TASK_EXITED) {
        DEBUG_LOG("affinity", "get_affinity invalid pid=%d\n", pid);
        return -1;
    }

    return (long)target->affinity_mask;
}
