#include <os/debug_log.h>
#include <stdarg.h>

#if CONFIG_DEBUG_LOG
void debug_log_emit(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vprintl(fmt, args);
    va_end(args);
}
#endif
