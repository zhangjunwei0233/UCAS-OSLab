#ifndef ASSERT_H
#define ASSERT_H

#ifdef BUILD_ON_HOST

#include_next <assert.h>

#else

#include <printk.h>

static inline void _panic(const char* file_name,int lineno, const char* func_name)
{
    printk("Assertion failed at %s in %s:%d\n\r",
           func_name,file_name,lineno);
    for(;;);
}

#define assert(cond)                                 \
    {                                                \
        if (!(cond)) {                               \
            _panic(__FILE__, __LINE__,__FUNCTION__); \
        }                                            \
    }

#endif

#define assertm(cond, msg)                           \
    do {                                             \
        if (!(cond)) {                               \
            printk("%s: ", (msg));                    \
            _panic(__FILE__, __LINE__,__FUNCTION__); \
        }                                            \
    } while (0)

#endif /* ASSERT_H */
