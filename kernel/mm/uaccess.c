#include <csr.h>
#include <os/string.h>
#include <os/uaccess.h>
#include <pgtable.h>
#include <type.h>
#include <os/debug_log.h>

static inline uint64_t read_sstatus(void)
{
    uint64_t value;
    asm volatile("csrr %0, sstatus" : "=r"(value));
    return value;
}

static inline void write_sstatus(uint64_t value)
{
    asm volatile("csrw sstatus, %0" : : "r"(value) : "memory");
}

static inline int is_kernel_address(const void *ptr)
{
    return (uintptr_t)ptr >= KERNEL_VA_BASE;
}

/*
 * If kernel wants to access current process's User pages (PTE with U bit set)
 * It need to set SUM field inside SSTATUES first
 *
 * This function provide such a wrapper
 */
int copy_from_user(void *dst, const void *src, size_t size)
{
    if (dst == NULL || src == NULL) {
        DEBUG_LOG("uaccess", "copy_from_user invalid args dst=%p src=%p size=%lu\n",
                  dst, src, size);
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    if (is_kernel_address(src)) {
        memcpy(dst, src, size);
        return 0;
    }

    uint64_t old = read_sstatus();
    write_sstatus(old | SR_SUM);
    memcpy(dst, src, size);
    write_sstatus(old);
    return 0;
}

/*
 * If kernel wants to access current process's User pages (PTE with U bit set)
 * It need to set SUM field inside SSTATUES first
 *
 * This fuction provide such a wrapper
 */
int copy_to_user(void *dst, const void *src, size_t size)
{
    if (dst == NULL || src == NULL) {
        DEBUG_LOG("uaccess", "copy_to_user invalid args dst=%p src=%p size=%lu\n",
                  dst, src, size);
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    if (is_kernel_address(dst)) {
        memcpy(dst, src, size);
        return 0;
    }

    uint64_t old = read_sstatus();
    write_sstatus(old | SR_SUM);
    memcpy(dst, src, size);
    write_sstatus(old);
    return 0;
}

/*
 * If kernel wants to access current process's User pages (PTE with U bit set)
 * It need to set SUM field inside SSTATUES first
 *
 * This fuction provide such a wrapper
 */
int copy_user_string(const char *user_ptr, char *kernel_buf, size_t buf_len)
{
    if (user_ptr == NULL || kernel_buf == NULL || buf_len == 0) {
        DEBUG_LOG("uaccess", "copy_user_string invalid args buf_len=%lu\n",
                  buf_len);
        return -1;
    }

    size_t copied = 0;
    while (copied < buf_len) {
        char ch = '\0';
        if (copy_from_user(&ch, user_ptr + copied, 1) != 0) {
            DEBUG_LOG("uaccess", "copy_user_string fault after %lu bytes\n",
                      copied);
            return -1;
        }
        kernel_buf[copied++] = ch;
        if (ch == '\0') {
            return 0;
        }
    }

    kernel_buf[buf_len - 1] = '\0';
    DEBUG_LOG("uaccess", "copy_user_string truncated string len=%lu\n", buf_len);
    return -1;
}
