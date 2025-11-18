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


### Task finished:

- [x] Added barrier implementation in `lock.h` and `lock.c`
- [x] Added condition variable implementation in `lock.h` and `lock.c`
