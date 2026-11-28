/*
 * XinM_Kernel - ARM64 virtual memory (4 KiB granule, 48-bit VA)
 *
 * TTBR0 carries per-task user address spaces; TTBR1 carries the kernel
 * high-half and the direct map.  The bootloader installs the initial tables
 * and the kernel adopts them, then allocates TTBR0 tables for user tasks.
 */
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"
#include "irq.h"
#include "arm64.h"

#define PTE_VALID       (1ULL << 0)
#define PTE_TABLE       (1ULL << 1)
#define PTE_AF          (1ULL << 10)
#define PTE_SH_INNER    (3ULL << 8)
#define PTE_ATTR_NORMAL (0ULL << 2)
#define PTE_AP_RO       (1ULL << 7)
#define PTE_AP_USER     (1ULL << 6)
#define PTE_PXN         (1ULL << 54)
#define PTE_UXN         (1ULL << 55)
#define ADDR_MASK       0x0000FFFFFFFFF000ULL

static u64 g_kernel_ttbr1;

static inline u64 read_ttbr0(void) { u64 v; __asm__ volatile ("mrs %0, ttbr0_el1" : "=r"(v)); return v & ADDR_MASK; }
static inline u64 read_ttbr1(void) { u64 v; __asm__ volatile ("mrs %0, ttbr1_el1" : "=r"(v)); return v & ADDR_MASK; }

static inline void flush_tlb_all(void)
{
    __asm__ volatile ("dsb ishst; tlbi vmalle1; dsb ish; isb" ::: "memory");
}

static inline void flush_tlb_page(u64 va)
{
    __asm__ volatile ("dsb ishst; tlbi vae1, %0; dsb ish; isb" :: "r"(va >> 12) : "memory");
}

static u64 alloc_table(void)
{
    return pmm_alloc_pages_zeroed(1);
}

u64 vmm_kernel_pml4(void) { return g_kernel_ttbr1; }

void vmm_init(void)
{
    g_kernel_ttbr1 = read_ttbr1();
    kprintf("[vmm] ARM64 TTBR1 @ %llx, TTBR0 @ %llx\n",
            (unsigned long long)g_kernel_ttbr1,
            (unsigned long long)read_ttbr0());
}

void vmm_switch(u64 ttbr0_phys)
{
    if (!ttbr0_phys) return;
    __asm__ volatile ("dsb ishst; msr ttbr0_el1, %0; dsb ish; isb" :: "r"(ttbr0_phys & ADDR_MASK) : "memory");
    flush_tlb_all();
}

u64 vmm_new_address_space(void)
{
    u64 p = alloc_table();
    if (!p) return 0;
    return p;
}

void vmm_destroy_address_space(u64 ttbr0_phys)
{
    if (!ttbr0_phys) return;
    u64 *l0 = (u64 *)phys_to_virt(ttbr0_phys);
    for (int i = 0; i < 256; i++) {
        if (!(l0[i] & PTE_VALID) || !(l0[i] & PTE_TABLE)) continue;
        u64 l1p = l0[i] & ADDR_MASK;
        u64 *l1 = (u64 *)phys_to_virt(l1p);
        for (int j = 0; j < 512; j++) {
            if (!(l1[j] & PTE_VALID) || !(l1[j] & PTE_TABLE)) continue;
            u64 l2p = l1[j] & ADDR_MASK;
            u64 *l2 = (u64 *)phys_to_virt(l2p);
            for (int k = 0; k < 512; k++) {
                if (!(l2[k] & PTE_VALID) || !(l2[k] & PTE_TABLE)) continue;
                pmm_free_page(l2[k] & ADDR_MASK);
            }
            pmm_free_page(l2p);
        }
        pmm_free_page(l1p);
    }
    pmm_free_page(ttbr0_phys);
}

static int walk(u64 table_phys, u64 va, int create, u64 **pte_out)
{
    u64 *l0 = (u64 *)phys_to_virt(table_phys);
    u64 i0 = (va >> 39) & 0x1FF;
    if (!(l0[i0] & PTE_VALID)) {
        if (!create) return -1;
        u64 p = alloc_table(); if (!p) return -1;
        l0[i0] = p | PTE_VALID | PTE_TABLE;
    }
    if (!(l0[i0] & PTE_TABLE)) return -1;
    u64 *l1 = (u64 *)phys_to_virt(l0[i0] & ADDR_MASK);
    u64 i1 = (va >> 30) & 0x1FF;
    if (!(l1[i1] & PTE_VALID)) {
        if (!create) return -1;
        u64 p = alloc_table(); if (!p) return -1;
        l1[i1] = p | PTE_VALID | PTE_TABLE;
    }
    if (!(l1[i1] & PTE_TABLE)) return -1;
    u64 *l2 = (u64 *)phys_to_virt(l1[i1] & ADDR_MASK);
    u64 i2 = (va >> 21) & 0x1FF;
    if (!(l2[i2] & PTE_VALID) || !(l2[i2] & PTE_TABLE)) {
        if (!create) return -1;
        u64 p = alloc_table(); if (!p) return -1;
        l2[i2] = p | PTE_VALID | PTE_TABLE;
    }
    u64 *l3 = (u64 *)phys_to_virt(l2[i2] & ADDR_MASK);
    *pte_out = &l3[(va >> 12) & 0x1FF];
    return 0;
}

static u64 leaf_attr(u64 flags)
{
    u64 a = PTE_VALID | PTE_TABLE | PTE_AF | PTE_SH_INNER | PTE_ATTR_NORMAL;
    if (flags & PTE_USER) a |= PTE_AP_USER;
    if (!(flags & PTE_WRITE)) a |= PTE_AP_RO;
    if (flags & PTE_NX) a |= PTE_UXN | PTE_PXN;
    return a;
}

int vmm_map_page(u64 table_phys, u64 virt, u64 phys, u64 flags)
{
    u64 *pte = 0;
    if (walk(table_phys, virt, 1, &pte) < 0) return -1;
    *pte = (phys & ADDR_MASK) | leaf_attr(flags);
    flush_tlb_page(virt);
    return 0;
}

int vmm_unmap_page(u64 table_phys, u64 virt)
{
    u64 *pte = 0;
    if (walk(table_phys, virt, 0, &pte) < 0 || !pte) return -1;
    if (*pte & PTE_VALID) {
        *pte = 0;
        flush_tlb_page(virt);
        return 0;
    }
    return -1;
}

u64 vmm_get_page(u64 table_phys, u64 virt)
{
    u64 *pte = 0;
    if (walk(table_phys, virt, 0, &pte) < 0 || !pte) return 0;
    if (!(*pte & PTE_VALID)) return 0;
    return (*pte & ADDR_MASK) | (virt & (PAGE_SIZE_ - 1));
}

int vmm_map_range(u64 table_phys, u64 virt, u64 phys, u64 size, u64 flags)
{
    size = ALIGN_UP(size, PAGE_SIZE_);
    for (u64 off = 0; off < size; off += PAGE_SIZE_)
        if (vmm_map_page(table_phys, virt + off, phys + off, flags) < 0)
            return -1;
    return 0;
}

void vmm_identity_map(u64 table_phys, u64 start, u64 end, u64 flags)
{
    start = ALIGN_DOWN(start, PAGE_SIZE_);
    end = ALIGN_UP(end, PAGE_SIZE_);
    for (u64 p = start; p < end; p += PAGE_SIZE_)
        vmm_map_page(table_phys, p, p, flags);
}

int vmm_copy_kernel_mappings(u64 table_phys)
{
    (void)table_phys;
    return 0;   /* TTBR1 is shared; nothing to copy into TTBR0. */
}

static void reserve_table(u64 pa, int level)
{
    pmm_mark_used_external(pa, PAGE_SIZE_);
    if (level >= 3) return;
    u64 *t = (u64 *)phys_to_virt(pa);
    for (int i = 0; i < 512; i++) {
        if ((t[i] & PTE_VALID) && (t[i] & PTE_TABLE))
            reserve_table(t[i] & ADDR_MASK, level + 1);
    }
}

void arch_reserve_page_tables(void)
{
    u64 ttbr0 = read_ttbr0();
    u64 ttbr1 = read_ttbr1();
    if (ttbr0) reserve_table(ttbr0, 0);
    if (ttbr1) reserve_table(ttbr1, 0);
}
