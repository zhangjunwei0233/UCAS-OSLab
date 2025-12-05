#ifndef __OS_VM_MANAGER_H__
#define __OS_VM_MANAGER_H__

#include <os/vmspace.h>
#include <pgtable.h>

struct pcb;

vm_space_t *vm_space_create(uintptr_t pgdir_pa);
void vm_space_put(vm_space_t *space);
vm_space_t *vm_space_lookup(uintptr_t pgdir_pa);

int vm_track_page_alloc(vm_space_t *space, uintptr_t va, uintptr_t kva);
vm_page_record_t *vm_track_find(vm_space_t *space, uintptr_t va);
void vm_track_forget(vm_space_t *space, uintptr_t va);
int vm_track_extract_page(vm_space_t *space, uintptr_t va, uintptr_t *out_kva);
void vm_track_forget_all(vm_space_t *space);

size_t vm_resident_pages(void);
int vm_ensure_space_budget(vm_space_t *space);
int vm_swap_in_page(vm_space_t *space, uintptr_t va, PTE *pte);
size_t vm_swap_total_bytes(void);
size_t vm_swap_free_bytes(void);

#endif /* __OS_VM_MANAGER_H__ */
