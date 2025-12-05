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
#include <screen.h>
#include <printk.h>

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

    // Read CPU frequency (｡•ᴗ-)_
    time_base = bios_read_fdt(TIMEBASE);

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

    // Init system call table (0_0)
    init_syscall_table();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");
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

    // Register STVEC and setup SSIE, STIE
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
