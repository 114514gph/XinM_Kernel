/*
 * XinM_Kernel - x86 descriptor tables and low-level setup interfaces
 */
#ifndef XINM_X86_SETUP_H
#define XINM_X86_SETUP_H

#include "types.h"
#include "../../include/bootinfo.h"

#if defined(__x86_64__)
struct x86_regs {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
    u64 vector, error;
    u64 rip, cs, rflags, rsp, ss;
};
#elif defined(__i386__)
struct x86_regs {
    u32 gs, fs, es, ds;
    u32 edi, esi, ebp, esp_dummy, ebx, edx, ecx, eax;
    u32 vector, error;
    u32 eip, cs, eflags, useresp, ss;
};
#elif defined(__aarch64__)
struct arm64_regs;
#endif

void gdt_init(u64 kernel_stack_top);
void idt_init(void);
void pic_init(void);
void pit_init(u32 hz);
void tss_set_rsp0(u64 rsp0);
void arch_early_init(const boot_info_t *bi);
void arch_enable_interrupts(void);
void arch_disable_interrupts(void);

#if defined(__aarch64__)
void arm64_early_init(const boot_info_t *bi);
#endif

#endif
