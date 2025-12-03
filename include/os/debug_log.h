#ifndef __OS_DEBUG_LOG_H__
#define __OS_DEBUG_LOG_H__

#include <printk.h>
#include <os/sched.h>
#include <os/smp.h>

#ifndef CONFIG_DEBUG_LOG
#define CONFIG_DEBUG_LOG 1
#endif

#if CONFIG_DEBUG_LOG
void debug_log_emit(const char *fmt, ...);

#define DEBUG_LOG(tag, fmt, ...)                                                \
    debug_log_emit("[dbg][%s][hart=%lu pid=%d] " fmt, tag,                      \
                   get_current_cpu_id(),                                        \
                   (current_running ? current_running->pid : -1),               \
                   ##__VA_ARGS__)

#define DEBUG_LOGF(fmt, ...)                                                    \
    debug_log_emit("[dbg][hart=%lu pid=%d] " fmt, get_current_cpu_id(),         \
                   (current_running ? current_running->pid : -1),               \
                   ##__VA_ARGS__)
#else
static inline void debug_log_emit(const char *fmt, ...)
{
    (void)fmt;
}

#define DEBUG_LOG(tag, fmt, ...) ((void)0)
#define DEBUG_LOGF(fmt, ...) ((void)0)
#endif

#endif /* __OS_DEBUG_LOG_H__ */
