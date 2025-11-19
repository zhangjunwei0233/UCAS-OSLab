#include <common.h>
#include <asm.h>
#include <asm/regs.h>
#include <asm/unistd.h>
#include <os/loader.h>
#include <os/irq.h>
#include <os/sched.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/time.h>
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>

#define VERSION_BUF 50
#define INPUT_BUF_LEN 64

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];
short task_num = 0;


static void init_jmptab(void)
{
    volatile long (*(*jmptab))() = (volatile long (*(*))())KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (long (*)())port_read_ch;
    jmptab[SD_READ]         = (long (*)())sd_read;
    jmptab[SD_WRITE]        = (long (*)())sd_write;
    jmptab[QEMU_LOGGING]    = (long (*)())qemu_logging;
    jmptab[SET_TIMER]       = (long (*)())set_timer;
    jmptab[READ_FDT]        = (long (*)())read_fdt;
    jmptab[MOVE_CURSOR]     = (long (*)())screen_move_cursor;
    jmptab[SCREEN_WRITE]    = (long (*)())screen_write;
    jmptab[SCREEN_REFLUSH]  = (long (*)())screen_reflush;
    jmptab[PRINT]           = (long (*)())printk;
    jmptab[YIELD]           = (long (*)())do_scheduler;
    jmptab[MUTEX_INIT]      = (long (*)())do_mutex_lock_init;
    jmptab[MUTEX_ACQ]       = (long (*)())do_mutex_lock_acquire;
    jmptab[MUTEX_RELEASE]   = (long (*)())do_mutex_lock_release;

    // TODO: [p2-task1] (S-core) initialize system call table.

}

static void init_task_info(void)
{
    uint32_t appinfo_size =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_APPINFO_SIZE_OFFSET);
    uint32_t appinfo_offset =
        *(uint32_t *)BOOT_INFO_ADDR(BOOT_INFO_APPINFO_OFFSET_OFFSET);
    task_num = *(short *)BOOT_INFO_ADDR(BOOT_INFO_TASKNUM_OFFSET);

    memset(tasks, 0, sizeof(tasks));

    if (task_num <= 0) {
        return;
    }

    if (task_num > TASK_MAXNUM) {
        task_num = TASK_MAXNUM;
    }

    if (appinfo_size > sizeof(task_info_t) * TASK_MAXNUM) {
        appinfo_size = sizeof(task_info_t) * TASK_MAXNUM;
    }

    uint32_t sector = appinfo_offset / SECTOR_SIZE;
    uint32_t sector_offset = appinfo_offset % SECTOR_SIZE;
    uint32_t bytes_to_read = sector_offset + appinfo_size;
    uint32_t sector_cnt = NBYTES2SEC(bytes_to_read);

    if (sector_cnt == 0) {
        task_num = 0;
        return;
    }

    static uint8_t raw_info_buf[SECTOR_SIZE * 8];

    bios_sd_read((unsigned)(uintptr_t)raw_info_buf, sector_cnt, sector);
    memcpy((uint8_t *)tasks, raw_info_buf + sector_offset, appinfo_size);

    bios_putstr("Available apps:\n\r");
    for (int i = 0; i < task_num; ++i) {
        tasks[i].name[TASK_NAME_LEN - 1] = '\0';
        bios_putstr("  - ");
        bios_putstr(tasks[i].name);
        bios_putstr("\n\r");
    }
}

/************************************************************/
static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */
    process_id = 1; // User Process starts from 1
    list_init(&ready_queue);
    list_init(&sleep_queue);

    // Initialize pid0_pcb (refers to the current main process)
    list_init(&pid0_pcb.list);
    list_init(&pid0_pcb.wait_list);
    pid0_pcb.pid = 0;
    pid0_pcb.kernel_sp = (ptr_t)pid0_stack;
    pid0_pcb.user_sp = (ptr_t)NULL;  // to be saved on SAVE_CONTEXT
    pid0_pcb.status = TASK_RUNNING;
    pid0_pcb.cursor_x = 0;
    pid0_pcb.cursor_y = 0;
    pid0_pcb.wakeup_time = 0;

    /* Ensure traps from pid0 have a valid kernel stack pointer in sscratch. */
    register reg_t scratch = (reg_t)(pid0_stack - sizeof(regs_context_t));
    asm volatile("csrw sscratch, %0" : : "r"(scratch) : "memory");

    // Initialize each task's PCB
    const char needed_tasks[][16] = {"shell"};
    int needed_tasks_num = 1;

    for (int i = 0; i < needed_tasks_num; ++i) {
        ptr_t entry = load_task_img(needed_tasks[i]);
        if (entry == 0) {
            // Skip invalid task entries
            continue;
        }

        pcb_t *target = &pcb[i];
        memset(target, 0, sizeof(pcb_t));

        // Allocate stack memory
        ptr_t kernel_stack_base = allocKernelPage(1);
        ptr_t user_stack_base = allocUserPage(1);
        ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;
        ptr_t user_stack_top = user_stack_base + PAGE_SIZE;
        target->kernel_stack_base = kernel_stack_base;
        target->user_stack_base = user_stack_base;

        // Initialize other parameters
        list_init(&target->list);
        list_init(&target->wait_list);
        target->pid = process_id++;
        target->status = TASK_READY;
        target->cursor_x = 0;
        target->cursor_y = 0;
        target->wakeup_time = 0;

        // Initialize stack
        init_pcb_stack(kernel_stack_top, user_stack_top, entry, target,
                       0, 0, 0, 0);

        // Append to Ready-Queue
        list_add_tail(&target->list, &ready_queue);
    }

    // Set current running
    current_running = &pid0_pcb;
}

static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    syscall[SYSCALL_EXEC]         = (long (*)())do_exec;
    syscall[SYSCALL_EXIT]         = (long (*)())do_exit;
    syscall[SYSCALL_SLEEP]        = (long (*)())do_sleep;
    syscall[SYSCALL_KILL]         = (long (*)())do_kill;
    syscall[SYSCALL_WAITPID]      = (long (*)())do_waitpid;
    syscall[SYSCALL_PS]           = (long (*)())do_process_show;
    syscall[SYSCALL_GETPID]       = (long (*)())do_getpid;
    syscall[SYSCALL_YIELD]        = (long (*)())do_scheduler;
    syscall[SYSCALL_WRITE]        = (long (*)())screen_write;
    syscall[SYSCALL_READCH]       = (long (*)())bios_getchar;
    syscall[SYSCALL_CURSOR]       = (long (*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH]      = (long (*)())screen_reflush;
    syscall[SYSCALL_CLEAR]        = (long (*)())screen_clear;
    syscall[SYSCALL_GET_TIMEBASE] = (long (*)())get_time_base;
    syscall[SYSCALL_GET_TICK]     = (long (*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT]    = (long (*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ]     = (long (*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long (*)())do_mutex_lock_release;
    syscall[SYSCALL_BARR_INIT]    = (long (*)())do_barrier_init;
    syscall[SYSCALL_BARR_WAIT]    = (long (*)())do_barrier_wait;
    syscall[SYSCALL_BARR_DESTROY] = (long (*)())do_barrier_destroy;
    syscall[SYSCALL_COND_INIT]    = (long (*)())do_condition_init;
    syscall[SYSCALL_COND_WAIT]    = (long (*)())do_condition_wait;
    syscall[SYSCALL_COND_SIGNAL]  = (long (*)())do_condition_signal;
    syscall[SYSCALL_COND_BROADCAST] = (long (*)())do_condition_broadcast;
    syscall[SYSCALL_COND_DESTROY] = (long (*)())do_condition_destroy;
    syscall[SYSCALL_SEMA_INIT]    = (long (*)())do_semaphore_init;
    syscall[SYSCALL_SEMA_UP]      = (long (*)())do_semaphore_up;
    syscall[SYSCALL_SEMA_DOWN]    = (long (*)())do_semaphore_down;
    syscall[SYSCALL_SEMA_DESTROY] = (long (*)())do_semaphore_destroy;
    syscall[SYSCALL_MBOX_OPEN]    = (long (*)())do_mbox_open;
    syscall[SYSCALL_MBOX_CLOSE]   = (long (*)())do_mbox_close;
    syscall[SYSCALL_MBOX_SEND]    = (long (*)())do_mbox_send;
    syscall[SYSCALL_MBOX_RECV]    = (long (*)())do_mbox_recv;
}
/************************************************************/

int main(void)
{
    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info();

    // Init Process Control Blocks |•'-'•) ✧
    init_pcb();
    printk("> [INIT] PCB initialization succeeded.\n");

    // Read CPU frequency (｡•ᴗ-)_
    time_base = bios_read_fdt(TIMEBASE);

    // Init lock mechanism o(´^｀)o
    init_locks();
    init_barriers();
    init_conditions();
    init_semaphores();
    init_mbox();
    printk("> [INIT] Lock mechanism initialization succeeded.\n");

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    // Init system call table (0_0)
    init_syscall();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");

    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    enable_interrupt();

    while (1) {
        // If you do non-preemptive scheduling, it's used to surrender control
        // do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        enable_preempt();
        asm volatile("wfi");
    }

    return 0;
}
