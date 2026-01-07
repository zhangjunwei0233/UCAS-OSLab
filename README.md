# UCAS Operating System Lab 2025

This repository captures my solutions for the 2025 UCAS Operating System Lab.

## Repository layout

- `arch/riscv/` – boot flow, crt0, SBI/BIOS interfaces, and low-level board code.
- `kernel/` – core subsystems (`sched`, `mm`, `irq`, `net`, `smp`, `syscall`).
- `drivers/`, `libs/`, `include/`, `init/` – support code that kernels link
  against.
- `tiny_libc/` – user-space ABI headers and lightweight libc required by tests.
- `test/` – runnable user workloads.
- `tools/` – host-side helpers such as `createimage`.
- `build/` – build output; safe to wipe with `make clean`.

## Getting started

1. **Toolchain** – Install the UCAS riscv64 toolchain + QEMU under
   `$HOME/OSLab-RISC-V` as recommended by the course (or use provided image).
2. **Build everything**
   ```sh
   make all
   ```
   This compiles the bootloader, kernel, user programs, and host utilities into
   `build/`.
3. **Run in QEMU**
   ```sh
   make run         # single core
   make run-smp     # multi core workload
   make run-net     # launch a virtual network card device. For project 5
   ```
   Use `make debug` followed by `make gdb` for a paused boot and remote
   debugging via `riscv64-unknown-linux-gnu-gdb`.
4. **Inspect output** – console logs are output to `oslab-log.txt`

## Branch map

- `main` – consolidation branch with cleaned summaries and helper docs.
- `Project1` … `Project6` – each branch corresponds to the matching lab
  checkpoint and contains the authoritative README/checkpoint notes.
- `preparation-class-homework` – course prep exercises and experiments.

## Project scope and implemented tasks

I finished the C core for Projects 1–4 and the A core for Projects 5–6.
S/A-core requirements are stable, while C-core extensions change every year.

**You can refer to distributed README.md under each project's branch for implementation details.**

### Project 1 – Boot Block, Image File, ELF Loading
- **S core**: boot block, memory init, load & run user programs.
- **A core**: rewrite `createimage.c` for a dense image layout.
- **C core**: user program listing and batch execution.

### Project 2 – Minimal Kernel & Scheduling
- **S core**: launch user tasks with cooperative scheduling; mutex locks.
- **A core**: syscall layer plus user/kernel split; timer interrupt + preemption.
- **C core**: workload-aware scheduler design.

### Project 3 – Process Management & IPC
- **S core**: simple shell, base commands, and process management syscalls
  (`exec`, `kill`, `exit`, `waitpid`); barrier and condition-variable sync.
- **A core**: mailbox IPC and multi-core kernel start-up.
- **C core**: task core affinity & mailbox deadlock prevention.

### Project 4 – Virtual Memory
- **S core**: enable paging, enter the kernel, and run user programs in their
  own address spaces; dynamic allocation with page-fault handling.
- **A core**: swap mechanism.
- **C core**: memory lookup command plus pipe-based IPC.

### Project 5 – Device Drivers
- **S core**: initialize the network card and send/receive packets via polling.
- **A core**: interrupt-driven TX/RX path.

### Project 6 – File System
- **S core**: simple physical file system with basic file operations.
- **A core**: support for large files, hard links, and extra shell commands.

## Further reading

- README files in each project branch – in-depth walkthroughs, task-by-task
  breakdowns, and any quirks discovered along the way.

