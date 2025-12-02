#ifndef INCLUDE_CROSS_PROC_H
#define INCLUDE_CROSS_PROC_H

#include <type.h>
#include <os/mm.h>

extern int user_memcpy_to_pgdir(uintptr_t pgdir, uintptr_t dst_va,
                                const void *src, size_t len);

#endif /* CROSS_PROC_H */
