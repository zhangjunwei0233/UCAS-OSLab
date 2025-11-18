#include <os/mm.h>

static ptr_t kernMemCurr = FREEMEM_KERNEL;
static ptr_t userMemCurr = FREEMEM_USER;

#define RECYCLED_LIMIT 64
static ptr_t recycled_kernel[RECYCLED_LIMIT];
static int recycled_kernel_top = -1;
static ptr_t recycled_user[RECYCLED_LIMIT];
static int recycled_user_top = -1;

static ptr_t take_recycled(ptr_t *stack, int *top, int numPage)
{
    if (numPage == 1 && *top >= 0) {
        return stack[(*top)--];
    }
    return 0;
}

static void recycle_page(ptr_t *stack, int *top, ptr_t base, int numPage)
{
    if (base == 0 || numPage != 1) {
        return;
    }
    if (*top + 1 < RECYCLED_LIMIT) {
        stack[++(*top)] = base;
    }
}

ptr_t allocKernelPage(int numPage)
{
    if (numPage == 1) {
        ptr_t reused = take_recycled(recycled_kernel, &recycled_kernel_top,
                                     numPage);
        if (reused != 0) {
            return reused;
        }
    }

    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    kernMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

ptr_t allocUserPage(int numPage)
{
    if (numPage == 1) {
        ptr_t reused = take_recycled(recycled_user, &recycled_user_top,
                                     numPage);
        if (reused != 0) {
            return reused;
        }
    }

    // align PAGE_SIZE
    ptr_t ret = ROUND(userMemCurr, PAGE_SIZE);
    userMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

void freeKernelPage(ptr_t base, int numPage)
{
    recycle_page(recycled_kernel, &recycled_kernel_top, base, numPage);
}

void freeUserPage(ptr_t base, int numPage)
{
    recycle_page(recycled_user, &recycled_user_top, base, numPage);
}
