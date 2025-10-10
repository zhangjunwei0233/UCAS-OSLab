#ifndef __INCLUDE_TINY_BATCH_H__
#define __INCLUDE_TINY_BATCH_H__

#define BATCH_PIPE_PHYS_ADDR 0x54000000UL
#define BATCH_PIPE_CAPACITY  64

static inline int batch_get_input(void)
{
    return *(volatile int *)BATCH_PIPE_PHYS_ADDR;
}

#endif
