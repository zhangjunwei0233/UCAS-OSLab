# Project 2 Walkthrough

## Task 1: Process Control and Scheduler

### Process management

On entering, kernel will create a new PCB block and allocate memory for each of the tasks (init/main.c:init_pcb).
The processes are managed in two queues:

```text
ready_queue -> task1 -> task 2 -> ...
sleep_queue -> task5 -> ...

default scheduler fallback: pid0_pcb
```
All user programs have a pid greater than 1. If None of them is Ready, the scheduler falls back to pid0_pcb (kernel/sched/sched.c).

### Process initialization

The PCB contain following params:

```C
// kernel/sched/sched.c

/* Process Control Block */
typedef struct pcb
{
    /* register context */
    // NOTE: this order must be preserved, which is defined in regs.h!!
    reg_t kernel_sp;
    reg_t user_sp;

    /* previous, next pointer */
    list_node_t list;

    /* process id */
    pid_t pid;

    /* BLOCK | READY | RUNNING */
    task_status_t status;

    /* cursor position */
    int cursor_x;
    int cursor_y;

    /* absolute tick to wake the sleeping PCB */
    uint64_t wakeup_time;

} pcb_t;

```
- status: initialize to READY
- pid: a unique number greater than 0
- list: a list_node to be inserted into ready_queue (include/os/list.h)
- kernel_sp, user_sp: allocated by a simple function (include/os/mm.h)

To launch a newly created process, its kernel stack is initialized with **False context** to pretend that
it was a running process halted by the kernel, which contains two blocks:

1. regs_context_t (include/os/sched.h) - initialise:
    - GPR (regs\[32\]) to zero, except preload regs\[REG_SP\] with **user** stack top, and regs\[REG_RA\] with **task entry**
    - CSR snapshots: set sstatus with SPP=0 and SPIE=1 so sret **returns to user mode**
2. switchto_context_t - Fill the 14 callee-saved slots so switch_to can pop a consistent frame:
    - Set the slot corresponding to ra to **ret_from_exception**
    - Put the **kernel** stack pointer into the saved sp slot.
    - Clear the remaining callee-saved registers (s0-s11).

So when the kernel whats to run this process, it could pass this process to `switch_to()` function as "next" param, then
1. `switch_to()` (arch/riscv/kernel/entry.S) will first push the prev process's context to stack, and restore this process's switchto_context_t to registers.
This will cause the kernel to jump to `ret_from_exception` function with kernel stack.
2. the `ret_from_exception` function with further recover the regs_context_t from kernel stack, jump to task entry with user stack, and proceed to execute the user program.

### Process switch

When a user program decides it has had enough of execution and wants to give way to other processes, it calls the `sys_yield()` function (tiny_libc/syscall.c).
Since `do_scheduler()` is registered as handler of YIELD (init/main.c), it eventualy calls `do_scheduler()`, which saves its context to stack, append it to the end
of the ready_queue, and switch to the next process.

> [!HINT] SP setup in process switch
>
> During process switch, a switch_context has to be pushed to kernel stack. When restore, this context is accessed from its PCB's kernel_stack pointer,
> thus **the pcb pointer should point to the end of the switch_context**.
> But the switch_context itself stores an sp inside. This sp is recovered during context switch and should point to the position before the switch_context,
> after restoring, the context's space should be popped and released. So **the stored context's sp should point to before the switch_context**.
>
> This is reason why the PCB's kernel stack is initialized with `pt_regs` on stack, while `pt_switchto` in pcb (main.c).

> [!HINT] pid0 setup
> pid0 is the default process run when no other process is ready. It should refer to the kernel's main process. In order to manage all processes in
> an uniformed way, we have to prepare 1 user stack as running stack and 1 kernel stack to store context during exception / process switch.
>
> - User stack: just use main process's original stack
> - kernel stack: use pid0_pcb's kernel stack
>
> We'll also need to consider how to initialize the process. For user process, we prepares a carved context with a switch frame and a reg frame.
> But now, since the process is already running, we don't need to carve and process before hand, and only need to make sure that its context is saved
> to pid0_pcb's kernel stack, and it is tracked by the pcb itself.
>
> 1. To achieve the first step, we need to initialize the `sscratch` reg mannually (init/main.c:init_pcb)
> 2. The second step is automatically achieved, since after SAVE_CONTEXT (entry.S), the sp is synchronized to its correspond PCB.


## Task 2: Mutex Lock

Mutex locks are kernel resources.

When a process need to access shared resources, it tells the kernel the resource's key,
and kernel will allocate a lock for this resource and returns its handle.
if the resource has already have a lock, it will directly return its handle. (kernel/locking:do_mutex_lock_init)

each lock contains the following struct members:

```C
// include/os/lock.h

typedef struct mutex_lock
{
    spin_lock_t lock; // contains lock status: UNLOCKED/LOCKED
    list_head block_queue;  // the resources' block_queue
    int key;  // the resource's key
} mutex_lock_t;
```
- key: denote the resource the lock is currently allocated to.
- lock: denote whether the resource is being accessed by a process.
- block_queue: maintains the processes waiting to access this resource.

### Mutex lock aquirement (kernel/locking:do_mutex_lock_acquire)

When a user process starts to read from/write to the shared resource, it will firstly try to acquire its lock.
- If the lock is UNLOCKED, it will lock it and return, thus the process continues executing.
- If the lock is LOCKED, that means some other process is occupying the lock. Then do_block() function will be called
to append this process to the lock's block_queue, and call do_scheduler() to switch to other ready tasks to run.

### Mutex lock releasement (kernel/locking:do_mutex_lock_release)

When a user process finished reading from/writing to the shared resource, it will call do_mutex_lock_release()
function to release the lock.

What this function does is that it will release the lock and try to unblock its next blocked process in the block_queue.


## Task 3: Exception and Syscall

On startup, an exception and irq handler table is registered in (irq.c)
and `stvec` is setup to point to `exception_handler_entry()` in `setup_exception()` function (trap.S).

When the user programs wants to generate a exception, it passes the arguments by reg and uses `ecall` instruction to make CPU save PC
to `sepc`, set `scause` to 8 (syscall) and jump to `stvec`, which is `exception_handler_entry()` (tiny_libc/syscall.c:invoke_syscall).

The `excetion_handler_entry()` (entry.S) is like this:

```asm
ENTRY(exception_handler_entry)
  /* save context via the provided macro */
  SAVE_CONTEXT

  /* load ret_from_exception into $ra so that we can return to
   * ret_from_exception when interrupt_help complete.
   */
  la t0, ret_from_exception
  mv ra, t0

  /* call interrupt_helper
   * NOTE: don't forget to pass parameters for it.
   */
  mv a0, sp
  csrr a1, CSR_STVAL
  csrr a2, CSR_SCAUSE
  la t0, interrupt_helper
  jr t0

ENDPROC(exception_handler_entry)
```
1. Saves context by pushing all the registers (gpr, csr) to stack.
2. Prepares `ra` so that the `interrupt_helper` returns to `ret_from_exception`.
3. Jump to `interrupt_helper` and pass sp, stval, scause as param.

Then inside interrupt_helper (irq.c):

```c
void interrupt_helper(regs_context_t *regs, uint64_t stval, uint64_t scause)
{
    // TODO: [p2-task3] & [p2-task4] interrupt handler.
    // call corresponding handler by the value of `scause`
    if (scause >> 63) {  // Interrupt
        irq_table[scause & 0x7fffffff](regs, stval, scause);
    } else {  // Exception
        exc_table[scause](regs, stval, scause);
    }
}
```
1. judge if the trap is an interrupt or and exception using the highest bit of scause, and call corresponding handlers.

The handler recovers the arguments which have been saved to kernel stack as CONTEXT and execute the program:

```c
void handle_syscall(regs_context_t *regs, uint64_t interrupt, uint64_t cause)
{
    /* TODO: [p2-task3] handle syscall exception */
    /**
     * HINT: call syscall function like syscall[fn](arg0, arg1, arg2),
     * and pay attention to the return value and sepc
     */
    uint64_t sysno = regs->regs[OFFSET_REG_A7 / sizeof(reg_t)];

    if (sysno >= NUM_SYSCALLS || syscall[sysno] == NULL) {
        printk("[SYS] Unknown syscall: %lu\n", sysno);
        regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = -1;
        regs->sepc += 4;
        return;
    }

    long ret = syscall[sysno](
        regs->regs[OFFSET_REG_A0 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A1 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A2 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A3 / sizeof(reg_t)],
        regs->regs[OFFSET_REG_A4 / sizeof(reg_t)]
    );

    regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = ret;  // overwrite a0 on stack
    regs->sepc += 4;  // To avoid infinite loop
}
```

Then on return from interrupt helper, it returns to `ret_from_exception()` function (entry.S), which is like this:

```asm
ENTRY(ret_from_exception)
  /* restore context via provided macro and return to sepc */
  /* NOTE: remember to check your sp, does it point to the right address? */
  RESTORE_CONTEXT
  sret
ENDPROC(ret_from_exception)
```

1. Restores the context by popping all the registers (gpr, csr) from stack.
2. use `sret` to switch from kernel mode to user mode and jump to `sepc` (sepc is set to sepc + 4 in syscall handler).

Finally the process returns to the next instruction of `ecall` with `a0` storing the
return value of the syscall, and continues to execute.

## Task 4: Timer Irq Handler and Preemptive Scheduling

Enable timer interruption. Kernel sets up timer for a certain interval, and after the interval, timer
sends an interruption handled by `handle_irq_timer()`: it re-arms the timer (`bios_set_timer(get_ticks() + TIMER_INTERVAL)`)
and calls `do_scheduler()` so the running task can be pre-empted.

- `init/main.c` programs the first timeout and enables both global (`enable_interrupt`) and per-source (`enable_preempt`)
  interrupt bits before dropping into the idle loop.
- `setup_exception()` in `trap.S` enables `SIE_STIE`, so supervisor timer IRQs vector into `exception_handler_entry`.
- `interrupt_helper()` routes scause 5 (S-timer) to `handle_irq_timer`, while other IRQs still go to `handle_other`.
- Because `do_scheduler()` now defaults to `pid0_pcb` when the ready queue is empty, the system keeps a safe idle thread
  running between ticks, and `check_sleeping()` unblocks sleepers exactly when their `wakeup_time` is reached.

## Task 5: Workload-Aware Scheduler

Task 5 replaces the FIFO ready queue with a vruntime-ordered CFS (Complete Fair Scheduler) variant policy that reacts to
live progress reports from the `fly*` programs.

- Every PCB now tracks `vruntime`, `last_sched_time`, `workload`. `sys_set_sche_workload()`
  lets user space publish its remaining distance; values are capped to guard against bogus reports.
- After each preemption, `do_scheduler()` records the time slice, scales it according to how far the task still
  is from the finish line, and inserts the task back into the ready queue sorted by vruntime. Slower/behind tasks (large
  workload gap) accumulate vruntime more slowly, so they win the race to the front.
- `do_scheduler()` always picks the vruntime minimum (or `pid0_pcb` when empty).

Together these rules keep the five planes roughly aligned: faster jobs report small workloads and accumulate vruntime
quickly, while slower planes get longer time slices until they reach the shared checkpoint.
