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

extern void ret_from_exception();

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
static void init_pcb_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    pcb_t *pcb)
{
     /* TODO: [p2-task3] initialization of registers on kernel stack
      * HINT: sp, ra, sepc, sstatus
      * NOTE: To run the task in user mode, you should set corresponding bits
      *     of sstatus(SPP, SPIE, etc.).
      */
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    memset(pt_regs, 0, sizeof(regs_context_t));
    pt_regs->sepc = (reg_t)entry_point;
    pt_regs->sstatus = (reg_t)SR_SPIE;
    pt_regs->regs[OFFSET_REG_RA / sizeof(reg_t)] = (reg_t)entry_point;
    pt_regs->regs[OFFSET_REG_SP / sizeof(reg_t)] = (reg_t)user_stack;
    pt_regs->regs[OFFSET_REG_TP / sizeof(reg_t)] = (reg_t)pcb;

    /* NOTE: you should prepare a stack, and push some values to
     * simulate a callee-saved context.
     */
    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));

    memset(pt_switchto, 0, sizeof(switchto_context_t));
    pt_switchto->regs[SWITCH_TO_RA / sizeof(reg_t)] = (reg_t)ret_from_exception;
    pt_switchto->regs[SWITCH_TO_SP / sizeof(reg_t)] = (reg_t)pt_regs;

    pcb->kernel_sp = (reg_t)pt_switchto;
    pcb->user_sp = user_stack;
}

static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */
    process_id = 1; // User Process starts from 1
    list_init(&ready_queue);
    list_init(&sleep_queue);
    // Initialize pid0_pcb
    list_init(&pid0_pcb.list);
    pid0_pcb.status = TASK_RUNNING;
    pid0_pcb.cursor_x = 0;
    pid0_pcb.cursor_y = 0;
    pid0_pcb.wakeup_time = 0;

    const char needed_tasks[][16] = {"print1", "print2", "lock1", "lock2", "sleep", "fly"};
    int needed_tasks_num = 6;

    // Initialize each task's PCB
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

        // Initialize other parameters
        list_init(&target->list);
        target->pid = process_id++;
        target->status = TASK_READY;
        target->cursor_x = 0;
        target->cursor_y = 0;
        target->wakeup_time = 0;

        // Initialize stack
        init_pcb_stack(kernel_stack_top, user_stack_top, entry, target);

        // Append to Ready-Queue
        list_add_tail(&target->list, &ready_queue);
    }

    current_running = &pid0_pcb;
}

static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    syscall[SYSCALL_SLEEP]        = (long (*)())do_sleep;
    syscall[SYSCALL_YIELD]        = (long (*)())do_scheduler;
    syscall[SYSCALL_WRITE]        = (long (*)())screen_write;
    syscall[SYSCALL_CURSOR]       = (long (*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH]      = (long (*)())screen_reflush;
    syscall[SYSCALL_GET_TIMEBASE] = (long (*)())get_time_base;
    syscall[SYSCALL_GET_TICK]     = (long (*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT]    = (long (*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ]     = (long (*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long (*)())do_mutex_lock_release;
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
    


    // char input_buf[INPUT_BUF_LEN];
    //
    // while (1) {
    //     bios_putstr("Select app> ");
    //     int len = 0;
    //     while (1) {
    //         int ch = bios_getchar();
    //         if (ch == -1) {
    //             continue;
    //         }
    //         if (ch == '\r' || ch == '\n') {
    //             bios_putstr("\n\r");
    //             break;
    //         }
    //         if ((ch == '\b' || ch == 127)) {
    //             if (len > 0) {
    //                 len--;
    //                 bios_putstr("\b \b");
    //             }
    //             continue;
    //         }
    //         if (len < INPUT_BUF_LEN - 1) {
    //             input_buf[len++] = (char)ch;
    //             bios_putchar(ch);
    //         }
    //     }
    //     input_buf[len] = '\0';
    //
    //     if (len == 0) {
    //         continue;
    //     }
    //
    //     uint64_t entry = load_task_img(input_buf);
    //     if (entry == 0) {
    //         bios_putstr("Unknown app. Available:\n\r");
    //         for (int i = 0; i < task_num; ++i) {
    //             bios_putstr("  - ");
    //             bios_putstr(tasks[i].name);
    //             bios_putstr("\n\r");
    //         }
    //         continue;
    //     }
    //
    //     void (*handler)() = (void (*)())entry;
    //     handler();
    // }

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // If you do non-preemptive scheduling, it's used to surrender control
        do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        // enable_preempt();
        // asm volatile("wfi");
    }

    return 0;
}
