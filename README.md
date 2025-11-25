# Project 3 Walkthrough


## Task 1: Simple Shell


Shell is a user program that allows interactive Process managing and execution.

On startup, the kernels loads and executes the Shell as default process with pid == 1.
Inside the shell, multiple kernel threads can be created to run different user programs.

shell receives user cmds and parse it into `name`, `argc` and `argv` can calls the corresponding syscall.

### Tasks finished:

- [x] Added process management syscalls:
    - Added syscall handlers inside `kernel/sched.c`
    - Regitstered new syscalls in `tiny_libc/syscall.c` and `init/main.c`
    - Changed `crt0.S` for user program to not return to RA, instead calls sys_exit() on exit.
    - changed `init/main.c` to only init and load shell process
- [x] Completed shell user program in `test/shell.c`
- [x] Keep track of process resource usage (stack mem & mutex lock) and auto release on kill.

## Task 2: barrier, condition variable and mailbox

condition variables and semaphores are **synchronization primitives** for multi-process cooperation

barrier is built upon them. It acts like a checkpoint that only allow a process to continue execution when
a certain number of process has reached this checkpoint.

mailbox is a typical IPC mechanism that simplifies the concept of msg sequence. It is built upon
synchronization primitives, following standard implementation of a **monitor**.


### Tasks finished:

- [x] Added barrier implementation in `lock.h` and `lock.c`
- [x] Added condition variable implementation in `lock.h` and `lock.c`

## Task 3: multi-core support

Each core acks like a worker to execute processes. It is important to understand what resources belong
to the process and what belong to the cores executing the process.

A core can be seen as a set of regfile, so it doesn't need to carry any resources. The stack, locks,
files and saved contexts all belongs to the process/thread(uniformly called task). Since a task can
only be executed by one core at a time, so we only need to maintain **one** copy of these resources,
stored in PCB block.

The only special resource that belongs to the core it the `current_running` pcb pointer. It is stored
in each core's `tp` pointer respectively.

Meanwhile, the analysis above is based on the fact that one process can only be executed by one core
at a time, but idle process needs special attention. As multiple cores can execute the idle process
at the same time, it is necessary to init a per-core idle process that possess their own stack and contexts.


### Tasks finished:

- [x] Implement Big Kernel Lock
    - implement lock function inside `kernel/smp/smp.c`
    - modify `entry.S` to acquire lock first in `exception_handler_entry`
    - modify `entry.S` to release lock in `ret_from_exception`.
- [x] Setup kernal stack for each CPU core.
    - in `head.S`, change CPU core's sp to "KERNEL_STACK + 2 * PAGE_SIZE * HART_ID"
    - modify `include/os/mm.h` to make "FREEMEM_KERNEL" start from "INIT_KERNEL_STACK + NR_CPUS * 2 * PAGE_SIZE"
    - in `sched.c`, changed pid0_stack and pid0_pcbs to arrays for each CPU core.
    - split main function to `__boot_core_main` and `__secondary_core_main`
        - `__boot_core_main` does global initialization, bind core 0 to idle_process 0.
        - `__secondary_core_main` binds core to its corresponding idle_process.
        - Finally, mark core as waked up. (if main core, wake up all other cores.)
- [x] Integrate with scheduler
    - Track current_running per hart so when `do_scheduler()` picks a next task it updates both tp and the
      bookkeeping array;
    - Audit any pid0_pcb comparisons (kill, exit, scheduler) to use the per-hart idle instances
      so no CPU mistakenly terminates another’s idle task.
- [x] Add soft interrupt handling.
    - Add a supervisor software-interrupt handler in `kernel/irq/irq.c` (clear sip’s SSIP bit and return) so future IPIs don’t panic
    - `setup_exception()` enables SIE_SSIE along with SIE_STIE.

## Task 4: taskset command

This task is relatively easy, we only need to keep track of the affinity mask and last hart in the PCB.

when scheduling, only pick the READY tasks that can be run on the local core.

### Tasks finished:

 - [x] Process metadata / inheritance
    - Extend pcb_t with CPU affinity mask (uint64_t) plus a last_hart tracker for ps output.
    - Initialize idle PCBs/shell PCBs with mask = (1 << NR_CPUS) - 1 inside `init/main.c`
    - make `do_exec()` copy current_running->mask so children inherit parents
 - [x] Scheduler enforcement
    - Teach `do_scheduler()` to skip ready tasks whose mask doesn’t include the local hart.
    - Update context-switch bookkeeping to set next->last_hart = hart_id
 - [x] Syscall surface
    - Add kernel helpers (do_set_affinity(pid, mask) / do_get_affinity(pid, uint64_t *mask) in `kernel/sched/sched.c`).
    - Expose them through new syscall numbers.
 - [x] Shell command implementation
    - Extend test/shell.c to parse taskset commands:
        - taskset mask program [args…] [&]: run program via `sys_exec`, then immediately call `sys_setaffinity(pid, mask)` so the child quickly adopts the requested CPUs even if it briefly ran elsewhere.
        - taskset -p mask pid: direct mask update for an existing process.
- [x] ps enhancements
    - Adjust do_process_show() to print each process’s allowed mask (hex) plus the hart it last ran on (or “-” if never scheduled).

## Task 5: mailbox deadlock prevention

mailbox send/recv operations can deadlock on SMP when two processes hold data from one mailbox while waiting to push into another.

We first reproduced the stalemate to validate the failure, then split the blocking operations across lightweight threads so each context only waits on one mailbox at a time.

### Tasks finished:

- [x] Deadlock reproduction
    - Added `mailbox_deadlock.c`, which pre-fills two unique mailboxes and spawns two workers that perform `recv` on one box then attempt to `send` a large payload to the other.
- [x] Minimal thread API
    - Added `sys_thread_create`, `sys_thread_join`, and `sys_thread_exit` plus kernel helpers (`do_thread_create`, etc.).
- [x] Threaded mailbox fix
    - Implemented `mailbox_threaded.c`, where each process spawns a producer thread (only `recv`) and a consumer thread (only `send`).
    - Shared payload buffers are handed off via a simple flag protected with `sys_yield`, removing the “hold-and-wait” condition.
