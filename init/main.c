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
#include <os/smp.h>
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

static void __setup_idle_pcbs(void);
static void __bind_cpu_idle(uint64_t hart);
static void __boot_core_init(uint64_t hart);
static void __secondary_core_init(uint64_t hart);
static void __start_cpu_timer(void);

static void __init_jmptab(void)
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
}

/*
 *  Read task info from SD card to Task info array
 */
static void __init_task_info(void)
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

/*
 *  Initialize idle processes' pcb blocks
 *
 *  Each CPU core has its own kernel stack and runs its own
 *  idle process (Since multiple CPU cores could idle at the
 *  same time, so we need seperate idle processes and
 *  resources like stack)
 */
static void __setup_idle_pcbs(void)
{
    for (uint64_t hart = 0; hart < NR_CPUS; ++hart) {
        pcb_t *idle = &pid0_pcb[hart];
        memset(idle, 0, sizeof(pcb_t));
        list_init(&idle->list);
        list_init(&idle->wait_list);
        idle->pid = 0;
        idle->status = TASK_RUNNING;
        idle->cursor_x = 0;
        idle->cursor_y = 0;
        idle->wakeup_time = 0;
        idle->last_hart = hart;
        idle->affinity_mask = (hart < 64) ? (1UL << hart) : 0;
        pid0_stack[hart] =
            INIT_KERNEL_STACK + (2 * hart + 1) * PAGE_SIZE;
        idle->kernel_sp = pid0_stack[hart];
        idle->user_sp = (ptr_t)NULL;
    }
}

static void __setup_initial_tasks_pcb(void)
{
    /* [p2-task1] load needed tasks and init their corresponding PCB */
    process_id = 1; // User Process starts from 1
    list_init(&ready_queue);
    list_init(&sleep_queue);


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
        target->affinity_mask =
            (NR_CPUS >= 64) ? ~0ULL : ((1UL << NR_CPUS) - 1);
        target->last_hart = NR_CPUS;

        // Initialize stack
        init_pcb_stack(kernel_stack_top, user_stack_top, entry, target,
                       0, 0, 0, 0);

        // Append to Ready-Queue
        list_add_tail(&target->list, &ready_queue);
    }
}

/*
 *  init_syscall  -  register a syscall table
 */
static void __init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    syscall[SYSCALL_EXEC]         = (long (*)())do_exec;
    syscall[SYSCALL_EXIT]         = (long (*)())do_exit;
    syscall[SYSCALL_SLEEP]        = (long (*)())do_sleep;
    syscall[SYSCALL_KILL]         = (long (*)())do_kill;
    syscall[SYSCALL_WAITPID]      = (long (*)())do_waitpid;
    syscall[SYSCALL_PS]           = (long (*)())do_process_show;
    syscall[SYSCALL_GETPID]       = (long (*)())do_getpid;
    syscall[SYSCALL_SET_AFFINITY] = (long (*)())do_set_affinity;
    syscall[SYSCALL_GET_AFFINITY] = (long (*)())do_get_affinity;
    syscall[SYSCALL_THREAD_CREATE]= (long (*)())do_thread_create;
    syscall[SYSCALL_THREAD_JOIN]  = (long (*)())do_thread_join;
    syscall[SYSCALL_THREAD_EXIT]  = (long (*)())do_thread_exit;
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

/*
 *  Activate cpu idle  -  Bind the running hart into its idle PCB
 *
 *  Bind the running hart to its idle PCB so the bootstrap context
 *  merges into the normal scheduler path:
 *  both `current_running` (via TP) and `sscratch` must already
 *  reference a valid PCB/trap frame before the first exception.
 */
static void __bind_cpu_idle(uint64_t hart)
{
    if (hart >= NR_CPUS) {
        hart = 0;
    }
    pcb_t *idle = &pid0_pcb[hart];
    current_running = idle;
    // Ensure traps from pid0 have a valid kernel stack pointer in sscratch
    reg_t scratch = (reg_t)(pid0_stack[hart] - sizeof(regs_context_t));
    asm volatile("csrw sscratch, %0" : : "r"(scratch) : "memory");
}

static void __start_cpu_timer(void)
{
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    enable_interrupt();
}

static void __boot_core_init(uint64_t hart)
{
    (void)hart;
    // Init jump table provided by kernel and bios(ΦωΦ)
    __init_jmptab();

    // Init task information (〃'▽'〃)
    __init_task_info();

    // Init Process Control Blocks |•'-'•) ✧
    __setup_idle_pcbs();
    __bind_cpu_idle(0);
    __setup_initial_tasks_pcb();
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

    // Init smp
    smp_init();

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    // Init system call table (0_0)
    __init_syscall();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");
}

static void __secondary_core_init(uint64_t hart)
{
    // Bind core to its idle process
    __bind_cpu_idle(hart);
}
/************************************************************/

int main(void)
{
    uint64_t hart = get_current_cpu_id();

    // Initialization
    if (hart == 0) {
        __boot_core_init(hart);
    } else {
        __secondary_core_init(hart);
    }

    // Register STVEC and setup SSIE, STIE
    setup_exception();

    // Turn on timer and setup SSTATUS
    __start_cpu_timer();

    // Mark current core as online
    smp_mark_online(hart);

    if (hart == 0) {
        // Wake the rest of the harts once global init is complete.
        wakeup_other_hart();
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
