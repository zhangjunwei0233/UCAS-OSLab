#ifndef INCLUDE_PRINTK_H_
#define INCLUDE_PRINTK_H_

#include <stdarg.h>

/* kernel print */
int vprintk(const char *fmt, va_list args);
int printk(const char *fmt, ...);

/* vt100 print */
int printv(const char *fmt, ...);

/* (QEMU-only) save print content to logfile */
int vprintl(const char *fmt, va_list args);
int printl(const char *fmt, ...);

#endif
