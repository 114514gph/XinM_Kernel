/*
 * XinM_Kernel - i686 IDT
 */
#include "x86_setup.h"
#include "string.h"
#include "kprintf.h"

struct idt_entry {
    u16 off_low;
    u16 sel;
    u8  zero;
    u8  type;
    u16 off_high;
} PACKED;

static struct idt_entry idt[256];
static struct {
    u16 limit;
    u32 base;
} PACKED idtr;

extern u32 isr_stub_table[256];

static void set_gate(u32 vec, u32 handler, u8 type)
{
    idt[vec].off_low = (u16)(handler & 0xFFFF);
    idt[vec].sel = 0x08;
    idt[vec].zero = 0;
    idt[vec].type = type;
    idt[vec].off_high = (u16)((handler >> 16) & 0xFFFF);
}

void idt_init(void)
{
    memset(idt, 0, sizeof(idt));
    for (u32 i = 0; i < 256; i++) {
        u8 type = 0x8E;
        if (i == 0x80) type = 0xEE;
        set_gate(i, isr_stub_table[i], type);
    }
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (u32)(uintptr_t)idt;
    __asm__ volatile ("lidt %0" :: "m"(idtr));
}
