/*
 * XinM_Kernel - timer tick and timekeeping
 */
#include "timer.h"
#include "sched.h"
#include "irq.h"
#include "kprintf.h"

u64 timer_ticks(void)
{
    return g_ticks;
}

u64 timer_ms(void)
{
    return g_ticks * 10;
}

void timer_irq(void)
{
    sched_tick();
}

void timer_delay_ms(u64 ms)
{
    u64 start = g_ticks;
    u64 ticks = (ms + 9) / 10;
    while (g_ticks - start < ticks) {
#if defined(__aarch64__)
        __asm__ volatile ("wfe");
#else
        __asm__ volatile ("pause");
#endif
    }
}
