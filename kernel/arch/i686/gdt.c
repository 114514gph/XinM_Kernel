/*
 * XinM_Kernel - i686 GDT and TSS (flat 4 GiB segments)
 */
#include "x86_setup.h"
#include "string.h"
#include "kprintf.h"

struct tss32 {
    u32 prev_tss;
    u32 esp0, ss0;
    u32 esp1, ss1, esp2, ss2;
    u32 cr3, eip, eflags;
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    u32 es, cs, ss, ds, fs, gs;
    u32 ldt;
    u16 trap;
    u16 iomap_base;
} PACKED;

static u32 gdt[14];
static struct tss32 tss;
static struct {
    u16 limit;
    u32 base;
} PACKED gdtr;

static void set_desc(u32 idx, u32 base, u32 limit, u8 access, u8 flags)
{
    u32 *e = &gdt[idx * 2];
    e[0] = (limit & 0xFFFF) | ((base & 0xFFFF) << 16);
    e[1] = ((base >> 16) & 0xFF) | (access << 8) |
           (((limit >> 16) & 0x0F) << 16) | ((flags & 0xF0) << 16) |
           ((base >> 24) << 24);
}

extern void gdt_load(u16 limit, u32 base);

void tss_set_rsp0(u64 rsp0) { tss.esp0 = (u32)rsp0; }

void gdt_init(u64 kernel_stack_top)
{
    memset(gdt, 0, sizeof(gdt));
    memset(&tss, 0, sizeof(tss));
    tss.esp0 = (u32)kernel_stack_top;
    tss.ss0 = 0x10;
    tss.iomap_base = sizeof(tss);

    set_desc(1, 0, 0xFFFFF, 0x9A, 0xC0); /* kernel code 0x08 */
    set_desc(2, 0, 0xFFFFF, 0x92, 0xC0); /* kernel data 0x10 */
    set_desc(3, 0, 0xFFFFF, 0xF2, 0xC0); /* user data   0x18 */
    set_desc(4, 0, 0xFFFFF, 0xFA, 0xC0); /* user code   0x20 */
    set_desc(5, (u32)(uintptr_t)&tss, sizeof(tss) - 1, 0x89, 0x00); /* TSS 0x28 */

    gdtr.limit = sizeof(gdt) - 1;
    gdtr.base = (u32)(uintptr_t)gdt;
    gdt_load(gdtr.limit, gdtr.base);
    kprintf("[gdt] loaded\n");

    __asm__ volatile ("movw $0x10, %%ax; movw %%ax, %%ds; movw %%ax, %%es; movw %%ax, %%ss" ::: "eax");
    __asm__ volatile ("xorw %%ax, %%ax; movw %%ax, %%fs; movw %%ax, %%gs" ::: "eax");
    kprintf("[gdt] ltr\n");
    __asm__ volatile ("movw $0x28, %%ax; ltr %%ax" ::: "eax");
    kprintf("[gdt] done\n");
}
