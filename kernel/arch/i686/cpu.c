/* XinM_Kernel - i686 CPU primitives */
#include "irq.h"
#include "types.h"

irq_flags_t irq_save(void)
{
    irq_flags_t f;
    __asm__ volatile ("pushfl; popl %0" : "=r"(f));
    __asm__ volatile ("cli");
    return f;
}

void irq_restore(irq_flags_t f)
{
    __asm__ volatile ("pushl %0; popfl" :: "r"(f) : "cc");
}

void irq_enable(void) { __asm__ volatile ("sti"); }
void irq_disable(void) { __asm__ volatile ("cli"); }

int irq_enabled(void)
{
    irq_flags_t f;
    __asm__ volatile ("pushfl; popl %0" : "=r"(f));
    return (f & (1u << 9)) != 0;
}

void arch_halt_forever(void) { for (;;) __asm__ volatile ("cli; hlt"); }
void arch_idle(void) { __asm__ volatile ("sti; hlt"); }
