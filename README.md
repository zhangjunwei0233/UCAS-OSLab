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

    /* time(seconds) to wake up sleeping PCB */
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


