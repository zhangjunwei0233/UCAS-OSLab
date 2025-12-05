
# Project4: Virtual Memory

## Relevant Knowledge


### How to translate vaddr into paddr? (Sv39 as example)

Each process has its own Page Tables, which is stored inside `satp`
register's PPN (Physical Page Number) field. (PPN field can be
viewed as a pointer pointing to the Page Table in pysical addr. In
this case, we use Sv39, so PPN is 44 bit long, each page is 4KB in
size. Thus `PPN << 12` produces the Page Table's pysical addr pointer
value.)

`satp` pointer:

| MODE |     ASID     |           PPN             |
<- 4 -> <---- 16 ----> <---------- 44 ----------->

- MODE: addr translation model, 8 for Sv39
- ASID: process id
- PPN: Pysical Page Number of first-level PT

each PTE (Page Table Entry) is 64 bit long, thus one PF (Page Frame)
can store exactly 4KB/64bit = 2^9 entrys. So, we can use a 9 bit long
VPN (Virual Page Number) to index a PTE in a PF. In Sv39, we use three
level PT, so we have 3*9 (VPN) + 12 (offset) = 39 bit virtual addr.

a PTE entry:
|  --  |             PPN             |     attr    |
 <-10-> <----------- 44  -----------> <---- 8 ---->

- --: reservered
- PPN: Pysical Page Number of next level PT (non-leaf node) / PF (leaf node)
- attr: attributes of the PF (leaf node) / all zeros (non-leaf node)

So the process of vaddr -> paddr translation could be represented as:

```C
// Input vaddr:
//    vpn[2] vpn[1] vpn[0] offset

PTE *pgdir[512];  // Highest level PT

// Use vpn2 to get second level PT
if (pgdir[vpn2] == 0) {  // Fail to index PTE using VPN
    raise_exception("page fault");
}
PTE *second_level_pgdir = get_va(pgdir[vpn2]);

// Use vpn1 to get third level PT
if (second_level_pgdir[vpn1] == 0) {
    raise_exception("page fault");
}
PTE *third_level_pgdir = get_va(second_level_pgdir[vpn1]);

// Use vpn0 to get pysical PF
if (third_level_pgdir[vpn0] == 0) {
    raise_exception("page fault");
}
uint64_t ppn = get_ppn(third_level_pgdir[vpn0]);

// Combine with offset to form paddr
uint64_t paddr = (ppn << 12) | offset;
```

### How sofware and Hardware cooperate?

virtual memory management is an art of software and hardware cooperation. As CPU
runs instructions in vaddr. It needs hardware to translate the vaddr into paddr.
But software also need to provide hardware with the Page Tables in translation,
and dynamically resolve Page Fault at run time.

0. Software: Enable VM and prepare Page Tabels & `satp` reg for each process.
1. Hardware: If vaddr is enabled, CPU first tries to took up TLB, then the
PT pointed by `satp` to translate vaddr into paddr
3. Hardware: Trigger exceptions on Fage Fault / Missing Permission.
4. Software: Handles these exceptions.
5. Software: Flush TLB on process switch to prevent reading into the wrong mappings.

### How can kernel manage physical memory?

When VM is enabled, every process, even kernel, runs in vaddr. If kernel's
vaddr doesn't have a fixed mapping with paddr, kernel will NOT be able to
manage physical memory (allocate, recycle, monitor...).

The way to solve this is to implement a fixed mapping between kernel's vaddr
and paddr. The most direct way is a SHIFT:

0xffffffc0_50200000 (vaddr) ~ 0x00000000_50200000 (paddr)
0xffffffc0_55200000 (vaddr) ~ 0x00000000_55200000 (paddr)

In that way, if kernel wants to access pmem at paddr, it only need to access
`KERNEL_VA_OFFSET + paddr` as vaddr.

Different processes have the same fixed kernel mapping, so they can use the same
kernel PTs.

## Task 1: boot kernel using VM

### Project Physical memory layout

- 0x5000_0000 ~ 0x5020_0000: Boot Block code and runtime memory
- 0x5020_0000 ~ 0x5100_0000: Kernel data/code
    - 0x5020_0000 ~ 0x5020_2000: temp stack for booting (`start.S`)
    - 0x5020_2000 ~ 0x5050_0000: Kernel code (`bootblock.S`)
    - 0x5050_0000 ~     ...    : Kernel stack for idle processes (`head.S`)
- 0x5100_0000 ~ 0x5200_0000: Kernel's Page Tables
- 0x5200_0000 ~ 0x6000_0000: Reserved for dynamic allocation (user program)

### Project Virtual memory layout

For user stack, virtual mem should look like this:

0x10000  ~      ...     : code and data
   ...   ~ 0xf_0001_0000: Stack top


### Project VM addr mappings

Kernel vaddr mappings: `arch/riscv/kernel/boot.c:setup_vm()`
1. PT stored in 0x5100_0000 (paddr)
1. 0x5000_0000 ~ 0x6000_0000:
    - mapped to 0xffff_ffc0_5000_0000 ~ 0xffff_ffc0_6000_0000
3. 0x5000_0000 ~ 0x5100_0000:
    - mapped to 0x5000_0000 ~ 0x5100_0000
    - This is a **temp** identity mapping: `_boot`, `_start`, the BOOT_INFO
      block, and the bootstrap stacks all continue to execute in this low physical
      window until every hart switches to the permanent high-VA stack.  If we
      dropped the mapping earlier (e.g., before the secondary hart wakes up),
      that hart would flip `satp`, take a page fault immediately when touching
      its still-low stack, and the system would hang before printing the
      `> [INIT] CPU #i has entered kernel with VM!` banner.  Once both harts have
      switched to their high stacks and read the boot info, `init/main.c`
      finally unmaps this range.
4. 0x5200_0000 ~ ...: (This part is mapped only in user processes)
    - mapped to user processes to store user process PTs, program image and User/Kernel stack. (`include/os/mm.h`)

### Boot process

Before enabling VM

1. `start.S`: Disable all interrupts, setup boot_stack_top_base
2. `boot.c`: setup kernel PTs, create kernel mapping and boot mapping (only main core)
            enable vm;

After enabling VM

3. `head.S`: clear BSS section (only main core), allocate bootstrap stack per hart.
4. `init/main.c`: Do initialization, release temp mapping.

### Tasks finished

- [x] Boot relocation and stacks
    - `bootblock.S` copies the kernel to 0x50202000
    - `_boot` runs on the temporary stack at 0x50202000
    - and `_start` immediately switches each hart onto its dedicated high-VA stack (offset from `0xffffffc050500000`) before touching C.
- [x] Sv39 helper & page-table bring-up
    - Filled in the pgtable helpers
    - built the early kernel page table in `boot.c` and enabled Sv39 on hart0/secondaries so the kernel text/data window (0xffffffc050000000–0xffffffc060000000) permanently maps physical 0x5000_0000–0x6000_0000.
- [x] Kernel init & temporary mapping teardown
    - `init/main.c` drops the low 0x5000_0000–0x5100_0000 identity map after all harts are online

## Task 1 continue: run user programs using VM

### User process creation

### Tasks finished

- [x] Per-process memory allocator + helper APIs
    - Finish `kernel/mm/mm.c` to hand out/fold back 4 KB physical pages carved from `FREEMEM_KERNEL`.
    - Keep simple bookkeeping (free list) so exit/kill can release user text/data/stack pages later.
- [x] Upgrade `do_exec()` to correctly work with VM.
    - Extend PCB to track its root page table PA.
    - Add handler `mm/cross_proc.c` to copy task img into newly created Process's user space.
    - And rework `load_task_img()` to create map and copy img to new Process's user space.
    - Allocate seperate kernel & user stack for new process. User stack top is 0xf0001000 in VM.
- [x] scheduler sets up new task's `satp` before each process switch.
- [x] Process releases Page Table mappings on terminate.
- [x] Upgrade `pthread_create()` to correctly work with VM.
    - store each thread's stack top inside the process's VM in different address.
- [x] User access helpers & console syscall
    - Added `copy_from_user`/`copy_to_user`/`copy_user_string` in `kernel/mm/uaccess.c` so the kernel can safely touch user pages by temporarily asserting `SR_SUM`.
    - route `SYSCALL_WRITE` through `screen_write_user()` which copies the user buffer into a bounded kernel scratch area first.

## Task 2: Dynamic Page Tables and On-demand Paging

### Tasks finished

- [x] Page-fault driven mapping
    - Created `handle_page_fault()` in `irq.c` so user-mode instruction/load/store faults lazily allocate a 4 KB page with `alloc_page_helper()`,
        program the PTE with user RWX permissions, flush the single-page TLB entry, and resume the process.
    - Guarded the handler with sanity checks (canonical user VA, valid page table).
    - kill the offending task through the normal scheduler path when allocation fails.

## Task 3: Swap Mechanism and Page Replacement


### Tasks finished

- [x] Address-space tracker & per-space metadata
    - Added `vm_space_t` descriptors referenced by every PCB (shared by threads) to record the root pgdir physical address,
        refcount, and the list of user pages (`vm_page_record_t`).
    - `vm_space_put()` now owns page-table teardown so only canonical user entries are reclaimed and the root pgdir is released
        once the last thread exits.
- [x] Resident-page budget and eviction queue
    - Every user page allocation runs through `vm_track_page_alloc()` so the kernel knows who owns each VPN, its current KVA,
        and (if swapped) which SD slot backs it.
    - Each `vm_space_t` now exposes a dedicated FIFO queue guarded by `CONFIG_VM_RESIDENT_LIMIT_PER_PROCESS`, so evictions only reclaim
        frames that belong to that address space. `vm_ensure_space_budget()` swaps out the oldest resident page for that process,
        writes it to SD, and encodes the slot ID in the PTE’s software bits.
- [x] Swap-in path wired into the fault handler
    - Page faults now probe the leaf PTE: if `_PAGE_SOFT` is set without `_PAGE_PRESENT`, `vm_swap_in_page()` allocates a fresh frame
        (evicting another victim if needed), reads the page back from SD, restores the normal RWX flags, and flushes the
        TLB before resuming user code.
- [x] SD-backed swap slots
    - Reserve swap slots at SD block `0x20000` (8 sectors per 4 KB page). The `image` rule now automatically appends 64 MB of zeroes
        via `dd if=/dev/zero of=image oflag=append conv=notrunc bs=512MB count=1` so QEMU swap I/O always lands inside the disk image.
- [x] Swap stress regression
    - Added `test/test_project4/test_swap.c`, which touches hundreds of pages starting at `0x20000000`, verifies data patterns after eviction,
    and can be tuned via `exec swap_stress <pages> &` to exercise the replacement policy under heavier loads.

### Critical Bug 1: TLB flush on other hart

Since I use a global FIFO list to track all the page records, when hart A picks a victim to swap out, it may
swap out a page that belongs to a process running on hartB. And after swap, you can only flush hart A's TLB.

If you leave hart B's TLB unflushed, the next time it may access a stale VA, leading to unexpected behaviors.

My solution is to write a `smp_tlb_broadcast()` funciton inside `smp_boot.c`, this function:
1. checks all CPU cores online.
1. For each CPU core, installs tlb flush signal. `tlb_cmds`
3. Send an Soft interrupt to all Cores.
4. Inside target harts' `handle_irq_soft()` handler, it call the `smp_ipi_handle()` to flush its TLB.

> [!NOTE] Update Note
> In most recent fix, I switch from global LRU list to per-process FIFO list, which walks around this
> entire issue.
> But this issue could also happen when running threads, cause threads shared the same vmspace and can
> be run on multiple cores at the same time. So I also removed thread implemetations.


### Critical Bug 2: Nested traps caused by Page Fault in Kernel

One Process Enters kernel on a trap (interrupt/excepion). Inside kernel, if kernel tries to access a User Space VA,
this page may have been swapped out, causing a Page Fault. This may happen when the kernel calls function inside `uaccess.c`

For example, User calls `printf`. `printf` is implemented with `sys_write` in `tiny_libc`, which passes only the pointer
to the char buffer. The pointer points to User Space, potentially causing the problem above.

My solution is to and new entry and ret point for nested kernel traps, which does not switch stack, and lock kernel
Then redirect STVEC to this entry on entering user entry, and restore STVEC when returning from user entry.

## Task 4: Free cmd

### Tasks finished

- [x] Add functions inside `mm.c` to query mem info.
- [x] Add functions inside `vm_manager.c` to query swap info.
- [x] Prepare syscall `sys_get_free_memory` to query these info from user space.
- [x] Added `free` cmd in `shell.c`
