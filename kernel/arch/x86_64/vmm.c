/*
 * XinM_Kernel - x86_64 virtual memory (4-level paging)
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"
#include "irq.h"

static u64 g_kernel_pml4;

static inline u64 read_cr3(void)
{
    u64 v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

static inline void write_cr3(u64 v)
{
    __asm__ volatile ("mov %0, %%cr3" :: "r"(v) : "memory");
}

static inline void invlpg(u64 va)
{
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
}

static u64 alloc_table(void)
{
    return pmm_alloc_pages_zeroed(1);
}

u64 vmm_kernel_pml4(void) { return g_kernel_pml4; }

void vmm_init(void)
{
    u64 old = read_cr3() & PAGE_MASK;
    u64 np = alloc_table();
    KASSERT(np != 0);
    u64 *newt = (u64 *)phys_to_virt(np);
    u64 *oldt = (u64 *)phys_to_virt(old);
    for (int i = 256; i < 512; i++) newt[i] = oldt[i];
    g_kernel_pml4 = np;
    write_cr3(np);
    kprintf("[vmm] kernel PML4 @ %llx (was %llx)\n",
            (unsigned long long)np, (unsigned long long)old);
}

void vmm_switch(u64 pml4_phys)
{
    write_cr3(pml4_phys & PAGE_MASK);
}

u64 vmm_new_address_space(void)
{
    u64 p = alloc_table();
    if (!p) return 0;
    u64 *n = (u64 *)phys_to_virt(p);
    u64 *k = (u64 *)phys_to_virt(g_kernel_pml4);
    for (int i = 256; i < 512; i++) n[i] = k[i];
    return p;
}

void vmm_destroy_address_space(u64 pml4_phys)
{
    if (!pml4_phys) return;
    u64 *pml4 = (u64 *)phys_to_virt(pml4_phys);
    for (int i = 0; i < 256; i++) {
        if (!(pml4[i] & PTE_PRESENT)) continue;
        u64 pdpt_p = pml4[i] & PAGE_MASK;
        u64 *pdpt = (u64 *)phys_to_virt(pdpt_p);
        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PTE_PRESENT) || (pdpt[j] & PTE_HUGE)) continue;
            u64 pd_p = pdpt[j] & PAGE_MASK;
            u64 *pd = (u64 *)phys_to_virt(pd_p);
            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PTE_PRESENT) || (pd[k] & PTE_HUGE)) continue;
                u64 pt_p = pd[k] & PAGE_MASK;
                pmm_free_page(pt_p);
            }
            pmm_free_page(pd_p);
        }
        pmm_free_page(pdpt_p);
    }
    pmm_free_page(pml4_phys);
}

/* flags for newly allocated intermediate tables */
static int walk(u64 pml4_phys, u64 va, int create, u64 flags, u64 **pte_out)
{
    u64 *pml4 = (u64 *)phys_to_virt(pml4_phys);
    u64 i1 = (va >> 39) & 0x1FF;
    if (!(pml4[i1] & PTE_PRESENT)) {
        if (!create) return -1;
        u64 p = alloc_table();
        if (!p) return -1;
        pml4[i1] = p | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    u64 *pdpt = (u64 *)phys_to_virt(pml4[i1] & PAGE_MASK);
    u64 i2 = (va >> 30) & 0x1FF;
    if (!(pdpt[i2] & PTE_PRESENT)) {
        if (!create) return -1;
        u64 p = alloc_table();
        if (!p) return -1;
        pdpt[i2] = p | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    u64 *pd = (u64 *)phys_to_virt(pdpt[i2] & PAGE_MASK);
    u64 i3 = (va >> 21) & 0x1FF;
    if (pd[i3] & PTE_HUGE) {
        if (create || !pte_out) return -1;
        *pte_out = &pd[i3];
        return 0;
    }
    if (!(pd[i3] & PTE_PRESENT)) {
        if (!create) return -1;
        u64 p = alloc_table();
        if (!p) return -1;
        pd[i3] = p | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    u64 *pt = (u64 *)phys_to_virt(pd[i3] & PAGE_MASK);
    *pte_out = &pt[(va >> 12) & 0x1FF];
    return 0;
}

int vmm_map_page(u64 pml4_phys, u64 virt, u64 phys, u64 flags)
{
    u64 *pte = 0;
    if (walk(pml4_phys, virt, 1, flags, &pte) < 0) return -1;
    *pte = (phys & PAGE_MASK) | (flags & ~PTE_HUGE) | PTE_PRESENT;
    invlpg(virt);
    return 0;
}

int vmm_unmap_page(u64 pml4_phys, u64 virt)
{
    u64 *pte = 0;
    if (walk(pml4_phys, virt, 0, 0, &pte) < 0 || !pte) return -1;
    if (pte && (*pte & PTE_PRESENT)) {
        *pte = 0;
        invlpg(virt);
        return 0;
    }
    return -1;
}

u64 vmm_get_page(u64 pml4_phys, u64 virt)
{
    u64 *pte = 0;
    if (walk(pml4_phys, virt, 0, 0, &pte) < 0 || !pte) return 0;
    if (!(*pte & PTE_PRESENT)) return 0;
    /* Bits 12..51 are the physical address; bit 63 is NX on x86_64. */
    return (*pte & 0x000FFFFFFFFFF000ULL) | (virt & (PAGE_SIZE_ - 1));
}

int vmm_map_range(u64 pml4_phys, u64 virt, u64 phys, u64 size, u64 flags)
{
    size = ALIGN_UP(size, PAGE_SIZE_);
    for (u64 off = 0; off < size; off += PAGE_SIZE_) {
        if (vmm_map_page(pml4_phys, virt + off, phys + off, flags) < 0)
            return -1;
    }
    return 0;
}

void vmm_identity_map(u64 pml4_phys, u64 start, u64 end, u64 flags)
{
    start = ALIGN_DOWN(start, PAGE_SIZE_);
    end = ALIGN_UP(end, PAGE_SIZE_);
    for (u64 p = start; p < end; p += PAGE_SIZE_)
        vmm_map_page(pml4_phys, p, p, flags);
}

int vmm_copy_kernel_mappings(u64 pml4_phys)
{
    u64 *dst = (u64 *)phys_to_virt(pml4_phys);
    u64 *src = (u64 *)phys_to_virt(g_kernel_pml4);
    for (int i = 256; i < 512; i++) dst[i] = src[i];
    return 0;
}

/* Reserve every page-table page currently reachable from CR3. */
void arch_reserve_page_tables(void)
{
    u64 cr3 = read_cr3() & PAGE_MASK;
    extern void pmm_mark_used_external(u64 phys, u64 size);
    pmm_mark_used_external(cr3, PAGE_SIZE_);
    u64 *pml4 = (u64 *)phys_to_virt(cr3);
    for (int i = 0; i < 512; i++) {
        if (!(pml4[i] & PTE_PRESENT)) continue;
        u64 pdpt_p = pml4[i] & PAGE_MASK;
        pmm_mark_used_external(pdpt_p, PAGE_SIZE_);
        u64 *pdpt = (u64 *)phys_to_virt(pdpt_p);
        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PTE_PRESENT) || (pdpt[j] & PTE_HUGE)) continue;
            u64 pd_p = pdpt[j] & PAGE_MASK;
            pmm_mark_used_external(pd_p, PAGE_SIZE_);
            u64 *pd = (u64 *)phys_to_virt(pd_p);
            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PTE_PRESENT) || (pd[k] & PTE_HUGE)) continue;
                pmm_mark_used_external(pd[k] & PAGE_MASK, PAGE_SIZE_);
            }
        }
    }
}
