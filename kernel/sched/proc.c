#include <os/sched.h>
#include <asm/regs.h>
#include <csr.h>
#include <os/lock_internal.h>
#include <os/string.h>
#include <os/task.h>
#include <os/uaccess.h>
#include <os/cross_proc.h>
#include <printk.h>
#include <os/loader.h>
#include <pgtable.h>
#include <os/debug_log.h>

#include "sched_internal.h"

pcb_t pcb[NUM_MAX_TASK];
ptr_t pid0_stack[NR_CPUS];
pcb_t pid0_pcb[NR_CPUS];

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

pid_t process_id = 1;

extern void ret_from_exception(void);

#define EXEC_MAX_ARGC 16
#define EXEC_MAX_ARG_LEN 64
#define EXEC_LOG(fmt, ...) DEBUG_LOG("exec", fmt, ##__VA_ARGS__)

/*===========================================================*/
// Helpers
/*===========================================================*/

/*
 * Check if a PTE could be freed on process kill
 *
 * Becuase user programs share the same L2/L3 tables with kernel,
 * freeing them will cause page faults.
 * So only mappings inside User Space (39-bit vaddr that start with 0)
 * are safe to free
 */
static inline int sched_should_free_pgdir_entry(int index, PTE entry)
{
    uint64_t user_mask = 1ull << (PPN_BITS - 1);
    if ((index & user_mask) != 0) {
        return 0;
    }
    if (!get_attribute(entry, _PAGE_USER)) {
        return 0;
    }
    return 1;
}

static void _release_waiters(pcb_t *task)
{
    while (!list_empty(&task->wait_list)) {
        list_node_t *node = task->wait_list.next;
        do_unblock(node);
    }
}

static int copy_user_args(int argc, char *argv_user[],
                          char *argv_kernel[], char arg_buf[][EXEC_MAX_ARG_LEN])
{
    if (argc == 0) {
        return 0;
    }

    if (argv_user == NULL) {
        return -1;
    }

    char *user_ptrs[EXEC_MAX_ARGC];
    if (copy_from_user(user_ptrs, argv_user,
                       sizeof(char *) * (size_t)argc) != 0) {
        return -1;
    }

    for (int i = 0; i < argc; ++i) {
        if (copy_user_string(user_ptrs[i], arg_buf[i], EXEC_MAX_ARG_LEN) != 0) {
            return -1;
        }
        argv_kernel[i] = arg_buf[i];
    }

    return 0;
}

static pcb_t *sched_alloc_pcb(void)
{
    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0 || pcb[i].status == TASK_EXITED) {
            pcb_t *slot = &pcb[i];
            memset(slot, 0, sizeof(pcb_t));
            list_init(&slot->list);
            list_init(&slot->wait_list);
            slot->last_hart = NR_CPUS;
            return slot;
        }
    }
    DEBUG_LOG("sched", "sched_alloc_pcb: exhausted pcb slots\n");
    return NULL;
}

static void init_pcb_stack(ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
                    pcb_t *task, reg_t arg0, reg_t arg1, reg_t arg2, reg_t arg3)
{
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    memset(pt_regs, 0, sizeof(regs_context_t));
    pt_regs->sepc = (reg_t)entry_point;
    pt_regs->sstatus = (reg_t)(SR_SPIE | SR_SUM);
    pt_regs->regs[OFFSET_REG_RA / sizeof(reg_t)] = (reg_t)entry_point;
    pt_regs->regs[OFFSET_REG_SP / sizeof(reg_t)] = (reg_t)user_stack;
    pt_regs->regs[OFFSET_REG_TP / sizeof(reg_t)] = (reg_t)task;
    pt_regs->regs[OFFSET_REG_A0 / sizeof(reg_t)] = arg0;
    pt_regs->regs[OFFSET_REG_A1 / sizeof(reg_t)] = arg1;
    pt_regs->regs[OFFSET_REG_A2 / sizeof(reg_t)] = arg2;
    pt_regs->regs[OFFSET_REG_A3 / sizeof(reg_t)] = arg3;

    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));

    memset(pt_switchto, 0, sizeof(switchto_context_t));
    pt_switchto->regs[SWITCH_TO_RA / sizeof(reg_t)] = (reg_t)ret_from_exception;
    pt_switchto->regs[SWITCH_TO_SP / sizeof(reg_t)] = (reg_t)pt_regs;

    task->kernel_sp = (reg_t)pt_switchto;
    task->user_sp = user_stack;
}

/*===========================================================*/
// PROCESS Relevant
/*===========================================================*/

// Setup Process User Stack (pass params)
static ptr_t setup_user_stack(uintptr_t pgdir, ptr_t user_stack_top,
                              int argc, char *argv[],
                              reg_t *out_a0, reg_t *out_a1)
{
    ptr_t sp = user_stack_top;
    reg_t argv_user[EXEC_MAX_ARGC];

    for (int i = 0; i < EXEC_MAX_ARGC; ++i) {
        argv_user[i] = 0;
    }

    if (argc == 0) {
        sp = ROUNDDOWN(sp, 16);
        sp -= sizeof(reg_t);
        reg_t zero = 0;
        if (user_memcpy_to_pgdir(pgdir, sp, &zero, sizeof(reg_t)) != 0) {
            EXEC_LOG("setup_user_stack: failed to zero terminator\n");
            return 0;
        }
        *out_a0 = 0;
        *out_a1 = sp;
        return sp;
    }

    if (argv == NULL) {
        EXEC_LOG("setup_user_stack: argv NULL with argc=%d\n", argc);
        return 0;
    }

    for (int i = argc - 1; i >= 0; --i) {
        char *arg = argv[i];
        if (arg == NULL) {
            EXEC_LOG("setup_user_stack: argv[%d] NULL\n", i);
            return 0;
        }

        size_t len = strlen(arg) + 1;
        sp -= len;
        if (user_memcpy_to_pgdir(pgdir, sp, arg, len) != 0) {
            EXEC_LOG("setup_user_stack: copy arg[%d] failed\n", i);
            return 0;
        }
        argv_user[i] = sp;
    }

    sp -= sizeof(reg_t);
    reg_t zero = 0;
    if (user_memcpy_to_pgdir(pgdir, sp, &zero, sizeof(reg_t)) != 0) {
        EXEC_LOG("setup_user_stack: argv terminator copy failed\n");
        return 0;
    }
    for (int i = argc - 1; i >= 0; --i) {
        sp -= sizeof(reg_t);
        if (user_memcpy_to_pgdir(pgdir, sp, &argv_user[i],
                                 sizeof(reg_t)) != 0) {
            EXEC_LOG("setup_user_stack: argv pointer copy failed idx=%d\n", i);
            return 0;
        }
    }

    *out_a0 = argc;
    *out_a1 = sp;

    sp = ROUNDDOWN(sp, 16);

    return sp;
}

// Free VM Mapping on exit
static void free_user_l3_table(PTE *pte)
{
    if (pte == NULL) {
        return;
    }
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        if (pte[i] == 0) {
            continue;
        }
        uintptr_t pa = get_pa(pte[i]);
        uintptr_t kva = (uintptr_t)pa2kva(pa);
        freePage(kva);
        pte[i] = 0;
    }
    freePage((ptr_t)pte);
}

static void free_user_l2_table(PTE *pmd)
{
    if (pmd == NULL) {
        return;
    }
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        PTE entry = pmd[i];
        if (entry == 0) {
            continue;
        }
        if (get_attribute(entry, _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)) {
            uintptr_t kva = (uintptr_t)pa2kva(get_pa(entry));
            freePage(kva);
            pmd[i] = 0;
            continue;
        }
        PTE *pte = (PTE *)pa2kva(get_pa(entry));
        free_user_l3_table(pte);
        pmd[i] = 0;
    }
    freePage((ptr_t)pmd);
}

/* Release the whole VM mapping of a process */
static void sched_release_address_space(pcb_t *task)
{
    if (task == NULL) {
        return;
    }

    if (task->pgdir_pa == 0 || task->pgdir_pa == PGDIR_PA) {
        return;
    }

    PTE *pgdir = (PTE *)pa2kva(task->pgdir_pa);
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        PTE entry = pgdir[i];
        if (entry == 0) {
            continue;
        }
        if (!sched_should_free_pgdir_entry(i, entry)) {
            continue;
        }
        if (get_attribute(entry, _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)) {
            uintptr_t kva = (uintptr_t)pa2kva(get_pa(entry));
            freePage(kva);
            pgdir[i] = 0;
            continue;
        }
        PTE *pmd = (PTE *)pa2kva(get_pa(entry));
        free_user_l2_table(pmd);
        pgdir[i] = 0;
    }

    freePage(pa2kva(task->pgdir_pa));
    task->pgdir_pa = 0;
}

// Activate satp on switch
void sched_activate_satp(pcb_t *task)
{
    uint64_t asid = (uint64_t)task->pid & ((1ull << 16) - 1);
    uint64_t target =
        ((uint64_t)SATP_MODE_SV39 << SATP_MODE_SHIFT) |
        (asid << SATP_ASID_SHIFT) |
        (task->pgdir_pa >> NORMAL_PAGE_SHIFT);

    asm volatile("csrw satp, %0" : : "r"(target) : "memory");
    local_flush_tlb_all();
}

// Release resources on exit
void sched_terminate_task(pcb_t *task)
{
    if (task == NULL || sched_is_idle_task(task)) {
        return;
    }

    task->status = TASK_EXITED;
    lock_release_dead_owner(task);
    sched_release_address_space(task);
    _release_waiters(task);
}

// Syscall handlers
pid_t do_exec(char *name, int argc, char *argv[])
{
    if (name == NULL) {
        EXEC_LOG("do_exec: NULL name\n");
        return -1;
    }

    if (argc < 0) {
        argc = 0;
    }

    if (argc > EXEC_MAX_ARGC) {
        EXEC_LOG("do_exec: argc %d exceeds limit\n", argc);
        return -1;
    }
    char kname[TASK_NAME_LEN];
    if (copy_user_string(name, kname, sizeof(kname)) != 0) {
        EXEC_LOG("do_exec: failed to copy task name\n");
        return -1;
    }
    char *kargv[EXEC_MAX_ARGC] = {0};
    char arg_buf[EXEC_MAX_ARGC][EXEC_MAX_ARG_LEN];
    if (argc > 0 &&
        copy_user_args(argc, argv, kargv, arg_buf) != 0) {
        EXEC_LOG("do_exec: failed to copy argv for %s\n", kname);
        return -1;
    }

    // Try to allocate a new PCB block
    pcb_t *new_task = sched_alloc_pcb();
    if (new_task == NULL) {
        EXEC_LOG("do_exec: exhausted PCB for %s\n", kname);
        return -1;
    }

    // Try to allocate memory for kernel stack and user PTs
    ptr_t kernel_stack_base = allocPage(1);
    ptr_t user_pgdir = allocPage(1);
    if (kernel_stack_base == 0 || user_pgdir == 0) {
        EXEC_LOG("do_exec: alloc stack/pgdir failed for %s\n", kname);
        if (kernel_stack_base != 0) {
            freePage(kernel_stack_base);
        }
        if (user_pgdir != 0) {
            freePage(user_pgdir);
        }
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    // Copy kernel's highest level PT to user PT
    share_pgtable(user_pgdir, (uintptr_t)pa2kva(PGDIR_PA));

    // Try to load task image
    uint64_t entry = 0;
    if (load_task_img(kname, (uintptr_t)user_pgdir, &entry) < 0) {
        EXEC_LOG("do_exec: load_task_img failed for %s\n", kname);
        freePage(kernel_stack_base);
        freePage(user_pgdir);
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    // Try to allocate space for user stack
    for (int i = 1; i <= USER_STACK_PAGES; ++i) {
        uintptr_t va = USER_STACK_ADDR - i * PAGE_SIZE;
        if (alloc_page_helper(va, (uintptr_t)user_pgdir) == 0) {
            EXEC_LOG("do_exec: stack page alloc failed pid=%d\n", new_task->pid);
            freePage(kernel_stack_base);
            freePage(user_pgdir);
            memset(new_task, 0, sizeof(pcb_t));
            return -1;
        }
    }

    // Fill in the PCB block
    ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;
    ptr_t user_stack_top = USER_STACK_ADDR;

    new_task->kernel_stack_base = kernel_stack_base;
    new_task->user_stack_base = 0;
    new_task->pid = process_id++;
    new_task->status = TASK_READY;
    new_task->cursor_x = 0;
    new_task->cursor_y = 0;
    new_task->wakeup_time = 0;
    uint64_t inherit_mask = current_running->affinity_mask;
    if (inherit_mask == 0) {
        inherit_mask = sched_all_cpu_mask();
    }
    new_task->affinity_mask = inherit_mask;
    new_task->last_hart = NR_CPUS;
    new_task->pgdir_pa = kva2pa(user_pgdir);

    // Initialize user stack (pass parameters)
    reg_t arg0 = 0, arg1 = 0;
    ptr_t user_init_sp = setup_user_stack((uintptr_t)user_pgdir,
                                          user_stack_top, argc, kargv,
                                          &arg0, &arg1);
    if (user_init_sp == 0) {
        EXEC_LOG("do_exec: setup_user_stack failed pid=%d\n", new_task->pid);
        freePage(kernel_stack_base);
        freePage(user_pgdir);
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    // Initialized pcb stack for process switch & context restore
    init_pcb_stack(kernel_stack_top, user_init_sp, entry, new_task,
                   arg0, arg1, 0, 0);

    // Insert into Ready queue
    list_add_tail(&new_task->list, &ready_queue);
    return new_task->pid;
}

void do_exit(void)
{
    if (sched_is_idle_task(current_running)) {
        DEBUG_LOG("sched", "do_exit ignored for idle task\n");
        return;
    }

    sched_terminate_task(current_running);
    do_scheduler();
}

int do_kill(pid_t pid)
{
    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || sched_is_idle_task(target)) {
        DEBUG_LOG("sched", "do_kill invalid pid=%d\n", pid);
        return -1;
    }

    if (target->status == TASK_EXITED || target->status == TASK_KILLED) {
        return 0;
    }

    if (target->status == TASK_BLOCKED) {
        lock_detach_blocked_task(target);
        list_del(&target->list);
        list_add_tail(&target->list, &ready_queue);
    }

    target->status = TASK_KILLED;
    return 0;
}

int do_waitpid(pid_t pid)
{
    if (pid <= 0) {
        DEBUG_LOG("sched", "do_waitpid invalid pid=%d\n", pid);
        return -1;
    }

    pcb_t *target = sched_find_pcb(pid);
    if (target == NULL || target == current_running) {
        DEBUG_LOG("sched", "do_waitpid target missing pid=%d\n", pid);
        return -1;
    }

    if (target->status == TASK_EXITED) {
        return pid;
    }

    do_block(&current_running->list, &target->wait_list);
    do_scheduler();
    return pid;
}

void do_process_show(void)
{
    printk("[Process Table]:\n");

    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == 0 || pcb[i].status == TASK_EXITED) {
            continue;
        }

        const char *status_str;
        switch (pcb[i].status) {
        case TASK_BLOCKED:
            status_str = "BLOCKED";
            break;
        case TASK_RUNNING:
            status_str = "RUNNING";
            break;
        case TASK_READY:
            status_str = "READY";
            break;
        case TASK_KILLED:
            status_str = "KILLED";
            break;
        default:
            status_str = "UNKNOWN";
            break;
        }

        uint64_t mask = pcb[i].affinity_mask;
        int is_running = (pcb[i].status == TASK_RUNNING &&
                          pcb[i].last_hart < NR_CPUS);
        if (is_running) {
            printk("[%d] PID : %d\tSTATUS : %s\tmask: 0x%lx Running on core %lu\n",
                   i, pcb[i].pid, status_str, mask, pcb[i].last_hart);
        } else {
            printk("[%d] PID : %d\tSTATUS : %s\tmask: 0x%lx\n",
                   i, pcb[i].pid, status_str, mask);
        }
    }
}

pid_t do_getpid(void)
{
    return current_running->pid;
}

/*===========================================================*/
// THREAD Relevant
/*===========================================================*/

#define THREAD_STACK_RESERVE (USER_STACK_PAGES * PAGE_SIZE * 4)  // Stack reserved for paren process
#define THREAD_STACK_SLOT    (USER_STACK_PAGES * PAGE_SIZE * 4)  // Stack space for each child thread

/* get stack top for thread with @pid */
static inline uintptr_t _thread_stack_top(pid_t pid)
{
    uintptr_t offset = THREAD_STACK_SLOT * (uintptr_t)pid;
    if (THREAD_STACK_RESERVE + offset >= USER_STACK_ADDR) {
        return 0;
    }
    return USER_STACK_ADDR - THREAD_STACK_RESERVE - offset;
}

// Create a new User stack mapping in current Page Table
static ptr_t sched_map_thread_stack(pcb_t *task)
{
    if (task == NULL || task->pgdir_pa == 0) {
        DEBUG_LOG("thread", "sched_map_thread_stack invalid task\n");
        return 0;
    }

    uintptr_t user_stack_top = _thread_stack_top(task->pid);
    if (user_stack_top == 0 ||
        user_stack_top <= USER_STACK_PAGES * PAGE_SIZE) {
        DEBUG_LOG("thread", "sched_map_thread_stack no space pid=%d\n", task->pid);
        return 0;
    }

    uintptr_t base = user_stack_top - USER_STACK_PAGES * PAGE_SIZE;
    uintptr_t pgdir = (uintptr_t)pa2kva(task->pgdir_pa);

    for (int i = 0; i < USER_STACK_PAGES; ++i) {
        uintptr_t va = base + (uintptr_t)i * PAGE_SIZE;
        if (alloc_page_helper(va, pgdir) == 0) {
            PTE *root = (PTE *)pgdir;
            for (int j = 0; j < i; ++j) {
                uintptr_t undo_va = base + (uintptr_t)j * PAGE_SIZE;
                unmap_user_page(root, undo_va);
            }
            DEBUG_LOG("thread", "sched_map_thread_stack alloc fail pid=%d\n", task->pid);
            return 0;
        }
    }

    task->user_stack_base = base;
    return user_stack_top;
}

// Syscall handlers
pid_t do_thread_create(ptr_t entry_point, ptr_t arg)
{
    if (entry_point == 0) {
        DEBUG_LOG("thread", "do_thread_create invalid entry\n");
        return -1;
    }

    // Allocate a new PCB block
    pcb_t *new_task = sched_alloc_pcb();
    if (new_task == NULL) {
        DEBUG_LOG("thread", "do_thread_create exhausted PCB\n");
        return -1;
    }

    // Allocate a separate kernel stack
    ptr_t kernel_stack_base = allocPage(1);
    if (kernel_stack_base == 0) {
        DEBUG_LOG("thread", "do_thread_create kernel stack alloc failed\n");
        memset(new_task, 0, sizeof(pcb_t));
        return -1;
    }

    ptr_t kernel_stack_top = kernel_stack_base + PAGE_SIZE;

    new_task->kernel_stack_base = kernel_stack_base;
    new_task->user_stack_base = 0;
    new_task->pid = process_id++;
    new_task->status = TASK_READY;
    new_task->cursor_x = 0;
    new_task->cursor_y = 0;
    new_task->wakeup_time = 0;
    uint64_t mask = current_running->affinity_mask;
    if (mask == 0) {
        mask = sched_all_cpu_mask();
    }
    new_task->affinity_mask = mask;
    new_task->last_hart = NR_CPUS;
    new_task->pgdir_pa = current_running->pgdir_pa;

    // Try to allocate a seperate User stack
    ptr_t user_stack_top = sched_map_thread_stack(new_task);
    if (user_stack_top == 0) {
        freePage(kernel_stack_base);
        memset(new_task, 0, sizeof(pcb_t));
        DEBUG_LOG("thread", "do_thread_create user stack alloc failed pid=%d\n",
                  new_task->pid);
        return -1;
    }

    init_pcb_stack(kernel_stack_top, user_stack_top, entry_point, new_task,
                   (reg_t)arg, 0, 0, 0);
    list_add_tail(&new_task->list, &ready_queue);
    return new_task->pid;
}

int do_thread_join(pid_t tid)
{
    return do_waitpid(tid);
}

void do_thread_exit(void)
{
    do_exit();
}
