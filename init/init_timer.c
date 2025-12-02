#include <os/irq.h>
#include <os/kernel.h>
#include <os/time.h>

void start_cpu_timer(void)
{
    bios_set_timer(get_ticks() + TIMER_INTERVAL);
    enable_interrupt();
}
