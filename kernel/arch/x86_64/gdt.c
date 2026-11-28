/*
 * XinM_Kernel - x86_64 GDT and TSS
 */
#include "x86_setup.h"
#include "string.h"
#include "kprintf.h"

struct tss64 {
    u32 reserved0;
    u64 rsp0;
    u64 rsp1;
    u64 rsp2;
    u64 reserved1;
    u64 ist1, ist2, ist3, ist4, ist5, ist6, ist7;
    u64 reserved2;
    u16 reserved3;
    u16 iomap_base;
} PACKED;

static u64 gdt[7];
static struct tss64 tss;
static struct {
    u16 limit;
    u64 base;
} PACKED gdtr;

static void set_desc(u64 *e, u8 access, u8 flags)
{
    /* flat 4 GiB segment: limit 0xFFFFF, base 0 */
    *e = 0x000000000000FFFFULL
       | ((u64)access << 40)
       | (0xFULL << 48)                 /* limit 16..19 */
       | ((u64)(flags & 0xF0) << 48);  /* G/L/DB/AVL */
}

static void set_tss(u64 *e, u64 base, u32 limit)
{
    e[0] = (limit & 0xFFFFULL)
         | ((base & 0xFFFFULL) << 16)
         | (((base >> 16) & 0xFFULL) << 32)
         | (0x89ULL << 40)
         | (((u64)((limit >> 16) & 0x0F)) << 48)
         | (((base >> 24) & 0xFFULL) << 56);
    e[1] = base >> 32;
}

extern void gdt_load(u16 limit, u64 base);
extern void gdt_reload_cs(void);

void tss_set_rsp0(u64 rsp0)
{
    tss.rsp0 = rsp0;
}

void gdt_init(u64 kernel_stack_top)
{
    memset(gdt, 0, sizeof(gdt));
    memset(&tss, 0, sizeof(tss));
    tss.rsp0 = kernel_stack_top;
    tss.iomap_base = sizeof(tss);

    set_desc(&gdt[1], 0x9A, 0xAF);     /* kernel code 0x08 */
    set_desc(&gdt[2], 0x92, 0xCF);     /* kernel data 0x10 */
    set_desc(&gdt[3], 0xF2, 0xCF);     /* user data   0x18 */
    set_desc(&gdt[4], 0xFA, 0xAF);     /* user code   0x20 */
    set_tss(&gdt[5], (u64)(uintptr_t)&tss, sizeof(tss) - 1);

    gdtr.limit = sizeof(gdt) - 1;
    gdtr.base = (u64)(uintptr_t)gdt;
    gdt_load(gdtr.limit, gdtr.base);
    gdt_reload_cs();

    __asm__ volatile ("movw $0x10, %%ax; movw %%ax, %%ds; movw %%ax, %%es; movw %%ax, %%ss" ::: "rax");
    __asm__ volatile ("xorw %%ax, %%ax; movw %%ax, %%fs; movw %%ax, %%gs" ::: "rax");
    __asm__ volatile ("movw $0x28, %%ax; ltr %%ax" ::: "rax");
}
