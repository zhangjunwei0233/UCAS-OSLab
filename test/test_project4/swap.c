#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define PAGE_SIZE 4096UL
#define DEFAULT_PAGES 256UL
#define REPORT_INTERVAL 64UL

/* Pick a VA range that stays well away from text/data/stack. */
#define STRESS_BASE 0x20000000UL

static inline uintptr_t page_va(size_t idx)
{
    return STRESS_BASE + idx * PAGE_SIZE;
}

static inline uint64_t pattern(size_t idx, uint64_t salt)
{
    return (idx * 0x1234abcdull) ^ (salt << 1) ^ 0xfeedf00dull;
}

static void touch_pass(size_t pages, uint64_t salt)
{
    for (size_t i = 0; i < pages; ++i) {
        volatile uint64_t *ptr = (uint64_t *)page_va(i);
        uint64_t val = pattern(i, salt);
        ptr[0] = val;
        ptr[(PAGE_SIZE / sizeof(uint64_t)) - 1] = ~val;
        if ((i % REPORT_INTERVAL) == 0) {
            printf("[swap_stress] write page %u va=0x%lx\n",
                   (unsigned)i, (unsigned long)page_va(i));
        }
    }
}

static int verify_pass(size_t pages, uint64_t salt)
{
    for (size_t i = 0; i < pages; ++i) {
        volatile uint64_t *ptr = (uint64_t *)page_va(i);
        uint64_t val = pattern(i, salt);
        if (ptr[0] != val ||
            ptr[(PAGE_SIZE / sizeof(uint64_t)) - 1] != ~val) {
            printf("[swap_stress] mismatch on page %u va=0x%lx "
                   "(got 0x%lx / 0x%lx expect 0x%lx / 0x%lx)\n",
                   (unsigned)i, (unsigned long)page_va(i),
                   (unsigned long)ptr[0],
                   (unsigned long)ptr[(PAGE_SIZE / sizeof(uint64_t)) - 1],
                   (unsigned long)val,
                   (unsigned long)(~val));
            return -1;
        }
        if ((i % REPORT_INTERVAL) == 0) {
            printf("[swap_stress] verify page %u va=0x%lx\n",
                   (unsigned)i, (unsigned long)page_va(i));
        }
    }
    return 0;
}

int main(int argc, char *argv[])
{
    size_t pages = DEFAULT_PAGES;
    if (argc > 1) {
        long tmp = atol(argv[1]);
        if (tmp > 0) {
            pages = (size_t)tmp;
        }
    }

    uint64_t salt = (uint64_t)clock();
    printf("[swap_stress] touching %u pages (~%u KB)\n",
           (unsigned)pages, (unsigned)(pages * 4));

    touch_pass(pages, salt);
    if (verify_pass(pages, salt) != 0) {
        printf("[swap_stress] verification failed\n");
        return 1;
    }

    /* Re-touch to keep pressure on the swapper and ensure it can fault back in */
    touch_pass(pages, salt ^ 0xdeadbeefdeadbeefull);
    if (verify_pass(pages, salt ^ 0xdeadbeefdeadbeefull) != 0) {
        printf("[swap_stress] second verification failed\n");
        return 1;
    }

    printf("[swap_stress] success! pages=%u\n", (unsigned)pages);
    return 0;
}
