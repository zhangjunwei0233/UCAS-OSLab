#include <os/init.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/sched.h>
#include <os/fs.h>

/*
 *  Initialize idle processes' pcb blocks
 *
 *  Each CPU core has its own kernel stack and runs its own
 *  idle process (Since multiple CPU cores could idle at the
 *  same time, so we need seperate idle processes and
 *  resources like stack)
 */
void setup_idle_pcbs(void)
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
        idle->cwd_ino = FS_ROOT_INO;
        ptr_t stack_base = allocPage(1);
        ptr_t stack_top = stack_base + PAGE_SIZE;
        pid0_stack[hart] = stack_top;
        idle->kernel_stack_base = stack_base;
        idle->kernel_sp = stack_top;
        idle->user_sp = (ptr_t)NULL;
        idle->pgdir_pa = PGDIR_PA;
    }
}

/*
 *  Activate cpu idle  -  Bind the running hart into its idle PCB
 *
 *  Bind the running hart to its idle PCB so the bootstrap context
 *  merges into the normal scheduler path:
 *  both `current_running` (via TP) and `sscratch` must already
 *  reference a valid PCB/trap frame before the first exception.
 */
void bind_cpu_idle(uint64_t hart)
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
