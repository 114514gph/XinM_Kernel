/*
 * XinM_Kernel - x86_64 bootloader page tables and kernel hand-off
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "../include/loader.h"

#define PTE_PRESENT  (1ULL << 0)
#define PTE_WRITE    (1ULL << 1)
#define PTE_USER     (1ULL << 2)
#define PTE_PWT      (1ULL << 3)
#define PTE_PCD      (1ULL << 4)
#define PTE_HUGE     (1ULL << 7)
#define PTE_GLOBAL   (1ULL << 8)
#define PTE_NX       (1ULL << 63)

#define DIRECT_MAP   0xFFFF800000000000ULL
#define KERNEL_BASE  0xFFFFFFFF80000000ULL

static EFI_PHYSICAL_ADDRESS g_pml4;

static EFI_STATUS alloc_zero_page(EFI_PHYSICAL_ADDRESS *out)
{
    EFI_STATUS s = loader_alloc_pages(1, out);
    if (EFI_ERROR(s)) return s;
    loader_memzero((void *)(UINTN)*out, 4096);
    return EFI_SUCCESS;
}

/* Map [pa, pa+size) at va using 2 MiB pages.  Both must be 2 MiB aligned. */
static EFI_STATUS map_2m(UINT64 *pml4, UINT64 va, UINT64 pa, UINT64 size, UINT64 flags)
{
    UINT64 *pdpt;
    if (!(pml4[(va >> 39) & 0x1FF] & PTE_PRESENT)) {
        EFI_PHYSICAL_ADDRESS p;
        EFI_STATUS s = alloc_zero_page(&p);
        if (EFI_ERROR(s)) return s;
        pml4[(va >> 39) & 0x1FF] = (UINT64)p | PTE_PRESENT | PTE_WRITE;
    }
    pdpt = (UINT64 *)(UINTN)(pml4[(va >> 39) & 0x1FF] & ~0xFFFULL);
    for (UINT64 giga = 0; giga < size; giga += 0x40000000ULL) {
        UINT64 cur_va = va + giga;
        UINT64 pdi = (cur_va >> 30) & 0x1FF;
        if (!(pdpt[pdi] & PTE_PRESENT)) {
            EFI_PHYSICAL_ADDRESS p;
            EFI_STATUS s = alloc_zero_page(&p);
            if (EFI_ERROR(s)) return s;
            pdpt[pdi] = (UINT64)p | PTE_PRESENT | PTE_WRITE;
        }
        UINT64 *pd = (UINT64 *)(UINTN)(pdpt[pdi] & ~0xFFFULL);
        UINT64 chunk = size - giga;
        if (chunk > 0x40000000ULL) chunk = 0x40000000ULL;
        for (UINT64 off = 0; off < chunk; off += 0x200000ULL) {
            UINT64 idx = ((cur_va + off) >> 21) & 0x1FF;
            pd[idx] = ((pa + giga + off) & ~0x1FFFFFULL) | flags | PTE_HUGE;
        }
    }
    return EFI_SUCCESS;
}

EFI_STATUS arch_setup_page_tables(EFI_SYSTEM_TABLE *st, elf_image_t *kernel,
                                   EFI_PHYSICAL_ADDRESS fb_base, UINT64 *fb_virt)
{
    EFI_PHYSICAL_ADDRESS pml4_pa;
    EFI_STATUS s = alloc_zero_page(&pml4_pa);
    if (EFI_ERROR(s)) return s;
    UINT64 *pml4 = (UINT64 *)(UINTN)pml4_pa;
    g_pml4 = pml4_pa;

    /* Identity map the first 8 GiB for firmware/driver survival. */
    s = map_2m(pml4, 0, 0, 8ULL * 1024 * 1024 * 1024, PTE_PRESENT | PTE_WRITE);
    if (EFI_ERROR(s)) return s;

    /* Higher-half direct map shares the identity PDPTs by pointing PML4[256]. */
    pml4[256] = pml4[0];

    /* Map the kernel image at its linked virtual address. */
    UINT64 ksize = (kernel->image_size + 0x1FFFFFULL) & ~0x1FFFFFULL;
    s = map_2m(pml4, kernel->vbase, kernel->pbase, ksize,
               PTE_PRESENT | PTE_WRITE | PTE_GLOBAL);
    if (EFI_ERROR(s)) return s;

    if (fb_base && fb_base < 0x200000000ULL) {
        *fb_virt = DIRECT_MAP + fb_base;
    } else if (fb_base) {
        /* Rare hardware: give the framebuffer its own 2 MiB-window alias. */
        UINT64 va = 0xFFFF900000000000ULL + (fb_base & 0x1FFFFFULL);
        UINT64 base = fb_base & ~0x1FFFFFULL;
        s = map_2m(pml4, va & ~0x1FFFFFULL, base, 0x200000ULL,
                   PTE_PRESENT | PTE_WRITE | PTE_PCD | PTE_PWT);
        if (EFI_ERROR(s)) return s;
        *fb_virt = va;
    } else {
        *fb_virt = 0;
    }

    return EFI_SUCCESS;
}

/* Windows x64 ABI: RCX=pml4, RDX=entry, R8=stack, R9=bootinfo */
extern void x86_64_switch_and_jump(UINT64 pml4, UINT64 entry, UINT64 stack, UINT64 bootinfo);

void arch_boot_kernel(EFI_SYSTEM_TABLE *st, elf_image_t *kernel,
                      boot_info_t *bi, UINT64 stack_top)
{
    (void)st; (void)bi;
    x86_64_switch_and_jump(g_pml4, kernel->entry, stack_top,
                           (UINT64)(UINTN)bi);
}
