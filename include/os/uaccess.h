#ifndef OS_UACCESS_H_
#define OS_UACCESS_H_

#include <type.h>

int copy_from_user(void *dst, const void *src, size_t size);
int copy_to_user(void *dst, const void *src, size_t size);
int copy_user_string(const char *user_ptr, char *kernel_buf, size_t buf_len);

#endif /* OS_UACCESS_H_ */
