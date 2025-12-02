#include "os/sched.h"
#include <asm/regs.h>
#include <csr.h>
#include <os/lock_internal.h>
#include <os/mm.h>
#include <os/sched_internal.h>
#include <os/string.h>
#include <os/task.h>
#include <pgtable.h>

pcb_t pcb[NUM_MAX_TASK];
ptr_t pid0_stack[NR_CPUS];
pcb_t pid0_pcb[NR_CPUS];

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

pid_t process_id = 1;

extern void ret_from_exception(void);


/*===========================================================*/
// Helpers
/*===========================================================*/

static void __release_waiters(pcb_t *task)
{
    while (!list_empty(&task->wait_list)) {
        list_node_t *node = task->wait_list.next;
        do_unblock(node);
    }
}

pcb_t *sched_idle_of(uint64_t hart)
{
    if (hart >= NR_CPUS) {
        hart = 0;
    }
    return &pid0_pcb[hart];
}

int sched_is_idle_task(pcb_t *task)
{
    if (task == NULL) {
        return 0;
    }
    for (int i = 0; i < NR_CPUS; ++i) {
        if (task == &pid0_pcb[i]) {
            return 1;
        }
    }
    return 0;
}

pcb_t *sched_find_pcb(pid_t pid)
{
    if (pid <= 0) {
        return NULL;
    }

    if (pid == 0) {
        return &pid0_pcb[0];
    }

    for (int i = 0; i < NUM_MAX_TASK; ++i) {
        if (pcb[i].pid == pid) {
            return &pcb[i];
        }
    }

    return NULL;
}

pcb_t *sched_alloc_pcb(void)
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
    return NULL;
}

/*===========================================================*/
// PROCESS Relevant
/*===========================================================*/

void init_pcb_stack(ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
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

static void free_user_l3_table(PTE *pte)
{
    if (pte == NULL) {
        return;
    }
    for (int i = 0; i < NUM_PTE_ENTRY; ++i) {
        if (pte[i] == 0) {
            continue;
        }
        uintptr_t kva = (uintptr_t)pa2kva(get_pa(pte[i]));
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
void sched_release_address_space(pcb_t *task)
{
    if (task == NULL) {
        return;
    }

    if (task->pgdir_pa == 0 || task->pgdir_pa == PGDIR_PA) {
        return;
    }

    PTE *pgdir = (PTE *)pa2kva(task->pgdir_pa);
    for (int i = 0; i < NUM_PTE_ENTRY / 2; ++i) {
        PTE entry = pgdir[i];
        if (entry == 0) {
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

void sched_terminate_task(pcb_t *task)
{
    if (task == NULL || sched_is_idle_task(task)) {
        return;
    }

    task->status = TASK_EXITED;
    lock_release_dead_owner(task);
    sched_release_address_space(task);
    __release_waiters(task);
}

/*===========================================================*/
// THREAD Relevant
/*===========================================================*/

#define THREAD_STACK_RESERVE (USER_STACK_PAGES * PAGE_SIZE * 4)  // Stack reserved for paren process
#define THREAD_STACK_SLOT    (USER_STACK_PAGES * PAGE_SIZE * 4)  // Stack space for each child thread

/* get stack top for thread with @pid */
static inline uintptr_t __thread_stack_top(pid_t pid)
{
    uintptr_t offset = THREAD_STACK_SLOT * (uintptr_t)pid;
    if (THREAD_STACK_RESERVE + offset >= USER_STACK_ADDR) {
        return 0;
    }
    return USER_STACK_ADDR - THREAD_STACK_RESERVE - offset;
}

ptr_t sched_map_thread_stack(pcb_t *task)
{
    if (task == NULL || task->pgdir_pa == 0) {
        return 0;
    }

    uintptr_t user_stack_top = __thread_stack_top(task->pid);
    if (user_stack_top == 0 ||
        user_stack_top <= USER_STACK_PAGES * PAGE_SIZE) {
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
            return 0;
        }
    }

    task->user_stack_base = base;
    return user_stack_top;
}

/*===========================================================*/
// AFFINITY Relevant
/*===========================================================*/

static uint64_t __all_cpu_mask_internal(void)
{
    if (NR_CPUS >= 64) {
        return ~0ULL;
    }
    return (1UL << NR_CPUS) - 1;
}

uint64_t sched_all_cpu_mask(void)
{
    return __all_cpu_mask_internal();
}

uint64_t sched_cpu_bit(uint64_t hart)
{
    if (hart >= 64) {
        return 0;
    }
    return (1UL << hart);
}

uint64_t sched_filter_mask(uint64_t mask)
{
    return mask & __all_cpu_mask_internal();
}
