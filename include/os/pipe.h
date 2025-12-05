#ifndef __OS_PIPE_H__
#define __OS_PIPE_H__

#include <type.h>

struct pcb;

void init_pipe(void);
int do_pipe_open(const char *name);
long do_pipe_give_pages(int pipe_idx, void *src, size_t length);
long do_pipe_take_pages(int pipe_idx, void *dst, size_t length);

int pipe_detach_blocked_task(struct pcb *task);
void pipe_release_dead_owner(struct pcb *task);

#endif /* __OS_PIPE_H__ */
