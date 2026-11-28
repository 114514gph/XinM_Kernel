/* XinM_Kernel - timer interface */
#ifndef XINM_TIMER_H
#define XINM_TIMER_H

#include "types.h"

u64 timer_ticks(void);
u64 timer_ms(void);
void timer_irq(void);
void timer_delay_ms(u64 ms);

#endif
