/*
 * XinM_Kernel - x86_64 IDT and interrupt entry
 */
#include "x86_setup.h"
#include "string.h"
#include "kprintf.h"

struct idt_entry {
    u16 off_low;
    u16 sel;
    u8  ist;
    u8  type;
    u16 off_mid;
    u32 off_high;
    u32 zero;
} PACKED;

static struct idt_entry idt[256];
static struct {
    u16 limit;
    u64 base;
} PACKED idtr;

extern u64 isr_stub_table[256];

static void set_gate(u32 vec, u64 handler, u8 type, u8 ist)
{
    struct idt_entry *e = &idt[vec];
    e->off_low = (u16)(handler & 0xFFFF);
    e->sel = 0x08;
    e->ist = ist;
    e->type = type;
    e->off_mid = (u16)((handler >> 16) & 0xFFFF);
    e->off_high = (u32)(handler >> 32);
    e->zero = 0;
}

void idt_init(void)
{
    memset(idt, 0, sizeof(idt));
    for (u32 i = 0; i < 256; i++) {
        u8 type = 0x8E; /* present, DPL0, 64-bit interrupt gate */
        if (i == 0x80 || i == 0x82) type = 0xEE; /* DPL3 for user syscalls */
        set_gate(i, isr_stub_table[i], type, 0);
    }
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (u64)(uintptr_t)idt;
    __asm__ volatile ("lidt %0" :: "m"(idtr));
}
