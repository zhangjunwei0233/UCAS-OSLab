#include <os/init.h>
#include <os/irq.h>
#include <os/lock.h>
#include <os/smp.h>
#include <printk.h>
#include <screen.h>

void init_kernel_subsystems(void)
{
    init_locks();
    init_barriers();
    init_conditions();
    init_semaphores();
    init_mbox();
    printk("> [INIT] Lock mechanism initialization succeeded.\n");

    smp_init();

    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");
}
