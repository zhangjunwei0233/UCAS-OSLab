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
    int input = batch_get_input();
    int result = input * input;

    bios_putstr("[batch_sq] ");
    print_int(result);
    bios_putstr("\n\r");
    return result;
}
