# Project 3 Walkthrough


## Simple Shell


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

## barrier, condition variable and mailbox


### Tasks finished:

- [x] Added barrier implementation in `lock.h` and `lock.c`
- [x] Added condition variable implementation in `lock.h` and `lock.c`

## multi-core support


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
