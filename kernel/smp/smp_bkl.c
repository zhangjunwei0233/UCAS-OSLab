#include <os/lock.h>
#include <os/smp.h>

#include "smp_internal.h"

static spin_lock_t kernel_lock;

void smp_bkl_init(void)
{
    spin_lock_init(&kernel_lock);
}

void lock_kernel(void)
{
    spin_lock_acquire(&kernel_lock);
}

void unlock_kernel(void)
{
    spin_lock_release(&kernel_lock);
}
