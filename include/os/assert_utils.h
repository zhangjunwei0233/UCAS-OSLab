#ifndef __OS_ASSERT_UTILS_H__
#define __OS_ASSERT_UTILS_H__

#ifndef CONFIG_KERNEL_ASSERT
#define CONFIG_KERNEL_ASSERT 1
#endif

#if CONFIG_KERNEL_ASSERT
#include <assert.h>
#define KERNEL_ASSERT(cond) assert(cond)
#define KERNEL_ASSERT_MSG(cond, msg) assert((cond) && (msg))
#else
#define KERNEL_ASSERT(cond) ((void)0)
#define KERNEL_ASSERT_MSG(cond, msg) ((void)0)
#endif

#endif /* __OS_ASSERT_UTILS_H__ */
