#include "os/sched.h"
#include "type.h"
#include <os/assert_utils.h>
#include <os/irq.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/string.h>
#include <os/time.h>
#include <os/smp.h>
#include <os/pipe.h>
#include <os/init.h>
#include <os/ioremap.h>
#include <os/fs.h>
#include <sys/syscall.h>
#include <screen.h>
#include <e1000.h>
#include <printk.h>
#include <plic.h>

#define VERSION_BUF 50

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

static void _boot_core_init(uint64_t hart);
static void _secondary_core_init(uint64_t hart);



static void _boot_core_init(uint64_t hart)
{
    (void)hart;
    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info();

    // Init Process Control Blocks |•'-'•) ✧
    setup_idle_pcbs();
    bind_cpu_idle(0);
    printk("> [INIT] PCB initialization succeeded.\n");

    // Read Flatten Device Tree (｡•ᴗ-)_
    time_base = bios_read_fdt(TIMEBASE);
    e1000 = (volatile uint8_t *)bios_read_fdt(ETHERNET_ADDR);
    uint64_t plic_addr = bios_read_fdt(PLIC_ADDR);
    uint32_t nr_irqs = (uint32_t)bios_read_fdt(NR_IRQS);
    printk("> [INIT] e1000: %lx, plic_addr: %lx, nr_irqs: %lx.\n", e1000, plic_addr, nr_irqs);

    // IOremap
    plic_addr = (uintptr_t)ioremap((uint64_t)plic_addr, 0x4000 * NORMAL_PAGE_SIZE);
    e1000 = (uint8_t *)ioremap((uint64_t)e1000, 8 * NORMAL_PAGE_SIZE);
    printk("> [INIT] IOremap initialization succeeded.\n");

    // Init lock mechanism o(´^｀)o
    init_locks();
    init_barriers();
    init_conditions();
    init_semaphores();
    init_mbox();
    init_pipe();
    smp_init();
    printk("> [INIT] Lock mechanism initialization succeeded.\n");

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    // [p5-task4] Init plic
    KERNEL_ASSERT(plic_init(plic_addr, nr_irqs) == 0);
    printk("> [INIT] PLIC initialized successfully. addr = 0x%lx, nr_irqs=0x%x\n",
           plic_addr, nr_irqs);

    // Init network device (Temporarily disabled for prj6)
    // e1000_init();
    // printk("> [INIT] E1000 device initialized successfully.\n");

    // Init system call table (0_0)
    init_syscall_table();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");

    // Init filesystem
    fs_init();
}

static void _secondary_core_init(uint64_t hart)
{
    // Bind core to its idle process
    bind_cpu_idle(hart);
}

int main(void)
{
    uint64_t hart = get_current_cpu_id();
    KERNEL_ASSERT(hart < NR_CPUS);

    // Initialization
    if (hart == 0) {
        _boot_core_init(hart);
    } else {
        _secondary_core_init(hart);
    }

    // Register STVEC and setup SSIE, STIE, SEIE
    setup_exception();

    // Turn on timer and setup SSTATUS
    start_cpu_timer();

    // Mark current core as online
    smp_mark_online(hart);

    if (hart == 0) {
        // Wake the rest of the harts once global init is complete.
        wakeup_other_hart();

        // [p4-task1] Release temp map
        PTE *pgdir = (PTE *)pa2kva(PGDIR_PA);
        unmap_large_page_range(pgdir, 0x50000000lu, 0x51000000lu);

        // Start shell process
        pid_t shell_pid = do_exec("shell", 0, NULL);
        KERNEL_ASSERT(shell_pid > 0);
        do_set_affinity(shell_pid, sched_all_cpu_mask());
    }


    while (1) {
        // If you do non-preemptive scheduling, it's used to surrender control
        // do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        enable_preempt();
        asm volatile("wfi");
    }

    return 0;
}
