#ifndef INCLUDE_INIT_H_
#define INCLUDE_INIT_H_

#include <type.h>

extern void init_syscall_table(void);
extern void init_jmptab(void);
extern void init_task_info(void);

extern void setup_idle_pcbs(void);
extern void bind_cpu_idle(uint64_t hart);

extern void start_cpu_timer(void);

#endif /* OS_INIT_H_ */
