/*
 * XinM_Kernel - i686 interrupt controller, PIT, exceptions, syscall gate
 */
#include "x86_setup.h"
#include "io.h"
#include "kprintf.h"
#include "irq.h"
#include "timer.h"
#include "keyboard.h"
#include "sched.h"
#include "uart.h"

static const char *exception_names[32] = {
    "divide error", "debug", "NMI", "breakpoint", "overflow", "bound range",
    "invalid opcode", "device not available", "double fault",
    "coprocessor segment overrun", "invalid TSS", "segment not present",
    "stack fault", "general protection", "page fault", "reserved",
    "x87 FPU error", "alignment check", "machine check", "SIMD FPU",
    "virtualization", "control protection", "reserved", "reserved",
    "reserved", "reserved", "reserved", "reserved", "hypervisor injection",
    "VMM communication", "security", "reserved"
};

void syscall_dispatch(void *regs);

void pic_init(void)
{
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    outb(0x21, 0xE8);
    outb(0xA1, 0xEF);
}

void pit_init(u32 hz)
{
    if (!hz) hz = 100;
    u32 divisor = 1193182u / hz;
    if (divisor > 0xFFFF) divisor = 0xFFFF;
    outb(0x43, 0x36);
    outb(0x40, (u8)(divisor & 0xFF));
    outb(0x40, (u8)((divisor >> 8) & 0xFF));
}

static void pic_eoi(u32 irq)
{
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

void exception_dispatch(struct x86_regs *r)
{
    u32 vec = r->vector & 0xFF;
    if (vec < 32) {
        u32 cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        kprintf("\n[exception] %u: %s  error=%x\n", vec, exception_names[vec], r->error);
        kprintf("  eip=%x cs=%x eflags=%x esp=%x ss=%x\n",
                r->eip, r->cs, r->eflags, r->useresp, r->ss);
        kprintf("  eax=%x ebx=%x ecx=%x edx=%x esi=%x edi=%x\n",
                r->eax, r->ebx, r->ecx, r->edx, r->esi, r->edi);
        if (vec == 14) kprintf("  page fault address (CR2) = %x\n", cr2);
        kpanic("unhandled CPU exception");
    }
    if (vec == 0x80) { syscall_dispatch(r); return; }
    if (vec >= 32 && vec < 48) {
        u32 irq = vec - 32;
        pic_eoi(irq);
        switch (irq) {
        case 0: timer_irq(); break;
        case 1: keyboard_irq(); break;
        case 4: uart_irq_handler(); break;
        case 12: break;
        default: break;
        }
    }
}

void arch_early_init(const boot_info_t *bi)
{
    kprintf("[arch] gdt\n");
    gdt_init(bi->stack_top);
    kprintf("[arch] idt\n");
    idt_init();
    kprintf("[arch] pic\n");
    pic_init();
    pit_init(100);
    kprintf("[arch] keyboard\n");
    keyboard_init();
    uart_irq_enable();
    kprintf("[arch] done\n");
}

void arch_enable_interrupts(void) { __asm__ volatile ("sti"); }
void arch_disable_interrupts(void) { __asm__ volatile ("cli"); }
