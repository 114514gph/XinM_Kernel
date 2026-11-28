/*
 * XinM_Kernel - i686 32-bit paging (two-level, 4 KiB pages)
 */
#include "mm.h"
#include "arch.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"

#define PD_INDEX(v) ((u32)(v) >> 22)
#define PT_INDEX(v) (((u32)(v) >> 12) & 0x3FF)

static u64 g_kernel_pd_phys;
static spinlock_t vmm_lock = SPINLOCK_INIT;

static inline u32 read_cr3(void)
{
    u32 v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

static inline void write_cr3(u32 v)
{
    __asm__ volatile ("mov %0, %%cr3" :: "r"(v) : "memory");
}

void vmm_init(void)
{
    g_kernel_pd_phys = read_cr3() & PAGE_MASK;
    kprintf("[vmm] i686 two-level paging, kernel PD @ %llx\n",
            (unsigned long long)g_kernel_pd_phys);
}

u64 vmm_kernel_pml4(void) { return g_kernel_pd_phys; }

u64 vmm_new_address_space(void)
{
    u64 pd_phys = pmm_alloc_pages_zeroed(1);
    if (!pd_phys) return 0;
    u32 *pd = (u32 *)phys_to_virt(pd_phys);
    u32 *kpd = (u32 *)phys_to_virt(g_kernel_pd_phys);
    /* Share the kernel/direct-map/framebuffer window (>= 0xC0000000). */
    for (u32 i = 0x300; i < 1024; i++) pd[i] = kpd[i];
    for (u32 i = 0; i < 0x300; i++) pd[i] = 0;
    return pd_phys;
}

int vmm_map_page(u64 pd_phys, u64 virt, u64 phys, u64 flags)
{
    u32 *pd = (u32 *)phys_to_virt(pd_phys);
    u32 di = PD_INDEX(virt);
    u32 ti = PT_INDEX(virt);
    if (pd[di] & PTE_HUGE) return -1;
    if (!(pd[di] & PTE_PRESENT)) {
        u64 pt_phys = pmm_alloc_pages_zeroed(1);
        if (!pt_phys) return -1;
        pd[di] = (u32)pt_phys | PTE_PRESENT | PTE_WRITE | PTE_USER;
    }
    u32 *pt = (u32 *)phys_to_virt(pd[di] & PAGE_MASK);
    pt[ti] = (u32)phys | (u32)flags;
    __asm__ volatile ("invlpg (%0)" :: "r"((u32)virt) : "memory");
    return 0;
}

int vmm_unmap_page(u64 pd_phys, u64 virt)
{
    u32 *pd = (u32 *)phys_to_virt(pd_phys);
    u32 di = PD_INDEX(virt);
    if (!(pd[di] & PTE_PRESENT) || (pd[di] & PTE_HUGE)) return -1;
    u32 *pt = (u32 *)phys_to_virt(pd[di] & PAGE_MASK);
    pt[PT_INDEX(virt)] = 0;
    __asm__ volatile ("invlpg (%0)" :: "r"((u32)virt) : "memory");
    return 0;
}

u64 vmm_get_page(u64 pd_phys, u64 virt)
{
    u32 *pd = (u32 *)phys_to_virt(pd_phys);
    u32 di = PD_INDEX(virt);
    if (!(pd[di] & PTE_PRESENT)) return 0;
    if (pd[di] & PTE_HUGE)
        return ((u64)(pd[di] & ~0x1FFFFFu) | ((u32)virt & 0x1FFFFF));
    u32 *pt = (u32 *)phys_to_virt(pd[di] & PAGE_MASK);
    u32 e = pt[PT_INDEX(virt)];
    return (e & PTE_PRESENT) ? (e & PAGE_MASK) : 0;
}

int vmm_map_range(u64 pd_phys, u64 virt, u64 phys, u64 size, u64 flags)
{
    for (u64 off = 0; off < size; off += PAGE_SIZE_)
        if (vmm_map_page(pd_phys, virt + off, phys + off, flags) < 0) return -1;
    return 0;
}

void vmm_identity_map(u64 pd_phys, u64 start, u64 end, u64 flags)
{
    for (u64 a = start; a < end; a += PAGE_SIZE_)
        vmm_map_page(pd_phys, a, a, flags);
}

int vmm_copy_kernel_mappings(u64 pd_phys)
{
    (void)pd_phys;
    return 0;
}

void vmm_switch(u64 pd_phys) { write_cr3((u32)pd_phys); }

void vmm_destroy_address_space(u64 pd_phys)
{
    u32 *pd = (u32 *)phys_to_virt(pd_phys);
    for (u32 i = 0; i < 0x300; i++) {
        if ((pd[i] & PTE_PRESENT) && !(pd[i] & PTE_HUGE))
            pmm_free_page(pd[i] & PAGE_MASK);
    }
    pmm_free_page(pd_phys);
}

void arch_reserve_page_tables(void)
{
    extern void pmm_mark_used_external(u64 phys, u64 size);
    u32 cr3 = read_cr3() & PAGE_MASK;
    pmm_mark_used_external(cr3, PAGE_SIZE_);
    u32 *pd = (u32 *)phys_to_virt(cr3);
    for (u32 i = 0; i < 1024; i++) {
        if (!(pd[i] & PTE_PRESENT) || (pd[i] & PTE_HUGE)) continue;
        pmm_mark_used_external(pd[i] & PAGE_MASK, PAGE_SIZE_);
    }
}
