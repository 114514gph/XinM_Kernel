/*
 * XinM_Kernel - interrupt control interface
 */
#ifndef XINM_IRQ_H
#define XINM_IRQ_H

#include "types.h"

typedef unsigned long irq_flags_t;

irq_flags_t irq_save(void);
void        irq_restore(irq_flags_t flags);
void        irq_enable(void);
void        irq_disable(void);
int         irq_enabled(void);
void        arch_halt_forever(void) NORETURN;
void        arch_idle(void);

#endif
