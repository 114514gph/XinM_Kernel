/*
 * XinM_Kernel - ARM64 CPU, GICv2 and generic timer
 */
#include "arm64.h"
#include "x86_setup.h"
#include "irq.h"
#include "kprintf.h"
#include "types.h"
#include "mm.h"
#include "timer.h"
#include "sched.h"
#include "syscall.h"

#define GICD_BASE 0x08000000ULL
#define GICC_BASE 0x08010000ULL

static inline u32 gicd_read(u32 off) { return *(volatile u32 *)(uintptr_t)(phys_to_virt(GICD_BASE) + off); }
static inline void gicd_write(u32 off, u32 v) { *(volatile u32 *)(uintptr_t)(phys_to_virt(GICD_BASE) + off) = v; }
static inline u32 gicc_read(u32 off) { return *(volatile u32 *)(uintptr_t)(phys_to_virt(GICC_BASE) + off); }
static inline void gicc_write(u32 off, u32 v) { *(volatile u32 *)(uintptr_t)(phys_to_virt(GICC_BASE) + off) = v; }

void arm64_vectors_init(void)
{
    extern char arm64_vectors[];
    u64 v = (u64)(uintptr_t)arm64_vectors;
    __asm__ volatile ("msr vbar_el1, %0; isb" :: "r"(v));
}

void arm64_irq_init(void)
{
    gicd_write(0x000, 0);                 /* disable distributor */
    /* PPI 30 = non-secure physical timer. */
    gicd_write(0x180 + (30 / 32) * 4, 1u << (30 % 32));
    gicd_write(0x280 + (30 / 32) * 4, 1u << (30 % 32));
    gicd_write(0x400 + (30 & ~3), 0);
    gicd_write(0x800 + (30 & ~3), 0x01010101u);
    gicd_write(0x100 + (30 / 32) * 4, 1u << (30 % 32));
    gicd_write(0x000, 1);
    gicc_write(0x004, 0xF0);              /* priority mask */
    gicc_write(0x008, 0x00);              /* binary point */
    gicc_write(0x000, 1);                 /* enable CPU interface */
}

u32 arm64_irq_ack(void)
{
    return gicc_read(0x00C);
}

void arm64_irq_eoi(u32 iar)
{
    gicc_write(0x010, iar);
}

void arm64_timer_init(u32 hz)
{
    u64 freq;
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
    if (!hz) hz = 100;
    u64 interval = freq / hz;
    __asm__ volatile ("msr cntp_tval_el0, %0" :: "r"(interval));
    __asm__ volatile ("msr cntp_ctl_el0, %0" :: "r"(1ULL));
}

void arm64_timer_rearm(void)
{
    u64 freq;
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile ("msr cntp_tval_el0, %0" :: "r"(freq / 100));
    __asm__ volatile ("msr cntp_ctl_el0, %0" :: "r"(1ULL));
}

irq_flags_t irq_save(void)
{
    u64 daif;
    __asm__ volatile ("mrs %0, daif; msr daifset, #2" : "=r"(daif));
    return (irq_flags_t)daif;
}

void irq_restore(irq_flags_t flags)
{
    __asm__ volatile ("msr daif, %0" :: "r"((u64)flags));
}

void irq_enable(void)
{
    __asm__ volatile ("msr daifclr, #2");
}

void irq_disable(void)
{
    __asm__ volatile ("msr daifset, #2");
}

int irq_enabled(void)
{
    u64 daif;
    __asm__ volatile ("mrs %0, daif" : "=r"(daif));
    return (daif & 0x80) == 0;
}

void arch_idle(void)
{
    __asm__ volatile ("wfi");
}

void arch_halt_forever(void)
{
    irq_disable();
    for (;;) __asm__ volatile ("wfi");
}

void arch_enable_interrupts(void) { irq_enable(); }
void arch_disable_interrupts(void) { irq_disable(); }

void arch_early_init(const boot_info_t *bi)
{
    (void)bi;
    arm64_vectors_init();
    arm64_irq_init();
    arm64_timer_init(100);
    arch_enable_interrupts();
}

void tss_set_rsp0(u64 rsp0)
{
    (void)rsp0;
}

void arm64_exception_dispatch(struct arm64_regs *r, u64 esr, u64 kind)
{
    if (kind == 1) {
        u32 iar = arm64_irq_ack();
        u32 irq = iar & 0x3FF;
        if (irq < 1020) arm64_irq_eoi(iar);
        if (irq == 30) {
            arm64_timer_rearm();
            timer_irq();
        }
        return;
    }
    if (kind == 0 && ((esr >> 26) & 0x3F) == 0x15) {
        syscall_dispatch(r);
        return;
    }
    u64 far = 0;
    __asm__ volatile ("mrs %0, far_el1" : "=r"(far));
    kprintf("[arm64] exception esr=%llx kind=%llu elr=%llx far=%llx\n",
            (unsigned long long)esr, (unsigned long long)kind,
            (unsigned long long)r->pc, (unsigned long long)far);
    arch_halt_forever();
}
