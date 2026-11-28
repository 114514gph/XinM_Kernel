/*
 * XinM_Kernel - x86 interrupt controller, PIT, exception dispatch
 */
#include "x86_setup.h"
#include "io.h"
#include "kprintf.h"
#include "irq.h"
#include "timer.h"
#include "keyboard.h"
#include "mouse.h"
#include "sched.h"
#include "uart.h"
#include "linux.h"
#include "win32.h"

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

void syscall_dispatch(struct x86_regs *regs);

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
    /* master: timer, keyboard, cascade, serial2. slave: mouse */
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
    u32 vec = (u32)(r->vector & 0xFF);

    if (vec < 32) {
        u64 cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        kprintf("\n[exception] %u: %s  error=%llx\n", vec, exception_names[vec],
                (unsigned long long)r->error);
        kprintf("  rip=%llx cs=%llx rflags=%llx rsp=%llx ss=%llx\n",
                (unsigned long long)r->rip, (unsigned long long)r->cs,
                (unsigned long long)r->rflags, (unsigned long long)r->rsp,
                (unsigned long long)r->ss);
        kprintf("  rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx\n",
                (unsigned long long)r->rax, (unsigned long long)r->rbx,
                (unsigned long long)r->rcx, (unsigned long long)r->rdx,
                (unsigned long long)r->rsi, (unsigned long long)r->rdi);
        if (vec == 14)
            kprintf("  page fault address (CR2) = %llx\n", (unsigned long long)cr2);
        kpanic("unhandled CPU exception");
    }

    if (vec == 0x80) {
        syscall_dispatch(r);
        return;
    }
    if (vec == 0x81) {
        linux_syscall_dispatch(r);
        return;
    }
    if (vec == 0x82) {
        win32_syscall_dispatch(r);
        return;
    }

    if (vec >= 32 && vec < 48) {
        u32 irq = vec - 32;
        pic_eoi(irq);
        switch (irq) {
        case 0: timer_irq(); break;
        case 1: keyboard_irq(); break;
        case 4: uart_irq_handler(); break;
        case 12: mouse_irq(); break;
        default: break;
        }
    }
}

static void enable_nxe(void)
{
    union { u64 v; struct { u32 lo, hi; } p; } efer;
    __asm__ volatile ("rdmsr" : "=a"(efer.p.lo), "=d"(efer.p.hi) : "c"(0xC0000080));
    efer.v |= 1ULL << 11;
    __asm__ volatile ("wrmsr" :: "c"(0xC0000080), "a"(efer.p.lo), "d"(efer.p.hi));
}

void arch_early_init(const boot_info_t *bi)
{
    enable_nxe();
    gdt_init(bi->stack_top);
    idt_init();
    pic_init();
    pit_init(100);
    keyboard_init();
    mouse_init();
    uart_irq_enable();
}

void arch_enable_interrupts(void) { __asm__ volatile ("sti"); }
void arch_disable_interrupts(void) { __asm__ volatile ("cli"); }
