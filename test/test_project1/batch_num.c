#include <kernel.h>
#include <batch.h>

static void print_int(int value)
{
    char buf[16];
    int idx = 0;
    int v = value;

    if (v == 0) {
        bios_putchar('0');
        return;
    }

    if (v < 0) {
        bios_putchar('-');
        v = -v;
    }

    while (v > 0 && idx < (int)sizeof(buf)) {
        buf[idx++] = (char)('0' + (v % 10));
        v /= 10;
    }

    while (idx > 0) {
        bios_putchar(buf[--idx]);
    }
}

int main(void)
{
    const int initial_value = 5;
    bios_putstr("[batch_num] ");
    print_int(initial_value);
    bios_putstr("\n\r");
    return initial_value;
}
