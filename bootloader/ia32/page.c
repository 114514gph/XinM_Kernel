/*
 * XinM_Kernel - IA32 bootloader page tables
 * Builds either 32-bit two-level tables (i686 kernel) or 4-level tables
 * for long-mode promotion to the x86_64 kernel.
 */
#include "../include/loader.h"

#define PTE_P 1ULL
#define PTE_W 2ULL
#define PTE_PCD 16ULL
#define PTE_PWT 8ULL
#define PTE_PS 128ULL
#define PTE_G 256ULL

#define DIRECT64 0xFFFF800000000000ULL
#define KERNEL64 0xFFFFFFFF80000000ULL
#define DIRECT32 0xE0000000U
#define KERNEL32 0xC0000000U
#define FB32_ALIAS 0xF1000000U

static EFI_STATUS alloc_zero_page(EFI_PHYSICAL_ADDRESS *out)
{
    EFI_STATUS s = loader_alloc_pages(1, out);
    if (EFI_ERROR(s)) return s;
    loader_memzero((void *)(UINTN)*out, 4096);
    return EFI_SUCCESS;
}

/* ---- 4-level tables for x86_64 promotion ---- */
static EFI_STATUS map2m64(UINT64 *pml4, UINT64 va, UINT64 pa, UINT64 size, UINT64 flags)
{
    UINT64 *pdpt;
    if (!(pml4[(va >> 39) & 0x1FF] & PTE_P)) {
        EFI_PHYSICAL_ADDRESS p;
        EFI_STATUS s = alloc_zero_page(&p);
        if (EFI_ERROR(s)) return s;
        pml4[(va >> 39) & 0x1FF] = (UINT64)p | PTE_P | PTE_W;
    }
    pdpt = (UINT64 *)(UINTN)(pml4[(va >> 39) & 0x1FF] & ~0xFFFULL);
    for (UINT64 giga = 0; giga < size; giga += 0x40000000ULL) {
        UINT64 cur = va + giga;
        UINT64 pdi = (cur >> 30) & 0x1FF;
        if (!(pdpt[pdi] & PTE_P)) {
            EFI_PHYSICAL_ADDRESS p;
            EFI_STATUS s = alloc_zero_page(&p);
            if (EFI_ERROR(s)) return s;
            pdpt[pdi] = (UINT64)p | PTE_P | PTE_W;
        }
        UINT64 *pd = (UINT64 *)(UINTN)(pdpt[pdi] & ~0xFFFULL);
        UINT64 chunk = size - giga;
        if (chunk > 0x40000000ULL) chunk = 0x40000000ULL;
        for (UINT64 off = 0; off < chunk; off += 0x200000ULL) {
            UINT64 idx = ((cur + off) >> 21) & 0x1FF;
            pd[idx] = ((pa + giga + off) & ~0x1FFFFFULL) | flags | PTE_PS;
        }
    }
    return EFI_SUCCESS;
}

EFI_STATUS ia32_setup_x64_pages(elf_image_t *kernel, UINT64 fb_base,
                                UINT64 *fb_virt, UINT64 *pml4_out)
{
    EFI_PHYSICAL_ADDRESS pml4_pa;
    EFI_STATUS s = alloc_zero_page(&pml4_pa);
    if (EFI_ERROR(s)) return s;
    UINT64 *pml4 = (UINT64 *)(UINTN)pml4_pa;

    /* Identity-map 4 GiB for the loader's low code and boot structures. */
    s = map2m64(pml4, 0, 0, 4ULL * 1024 * 1024 * 1024, PTE_P | PTE_W);
    if (EFI_ERROR(s)) return s;

    /* Share the identity PDPT for the higher-half direct map. */
    pml4[256] = pml4[0];

    UINT64 ksize = (kernel->image_size + 0x1FFFFFULL) & ~0x1FFFFFULL;
    s = map2m64(pml4, kernel->vbase, kernel->pbase, ksize, PTE_P | PTE_W | PTE_G);
    if (EFI_ERROR(s)) return s;

    if (fb_base && fb_base < 0x100000000ULL)
        *fb_virt = DIRECT64 + fb_base;
    else
        *fb_virt = 0;
    *pml4_out = pml4_pa;
    return EFI_SUCCESS;
}

/* ---- 32-bit two-level tables for i686 ---- */
EFI_STATUS ia32_setup_i686_pages(elf_image_t *kernel, UINT64 fb_base,
                                 UINT64 fb_size, UINT64 *fb_virt, UINT64 *pd_out)
{
    EFI_PHYSICAL_ADDRESS pd_pa;
    EFI_STATUS s = alloc_zero_page(&pd_pa);
    if (EFI_ERROR(s)) return s;
    UINT32 *pd = (UINT32 *)(UINTN)pd_pa;

    /* Identity-map the first 512 MiB using 4 MiB PSE pages. */
    for (UINT32 i = 0; i < 128; i++)
        pd[i] = (i << 22) | PTE_P | PTE_W | PTE_PS;

    /* Direct map: 0xE0000000..0x100000000 -> 0..512 MiB. */
    for (UINT32 i = 0; i < 128; i++)
        pd[0x380 + i] = (i << 22) | PTE_P | PTE_W | PTE_PS;

    /* Kernel image at 0xC0000000 (pbase is 4 MiB aligned by elf_load). */
    UINT64 ksize = (kernel->image_size + 0x3FFFFFULL) & ~0x3FFFFFULL;
    UINT32 kbase = (UINT32)kernel->vbase;
    UINT32 pbase = (UINT32)kernel->pbase;
    for (UINT64 off = 0; off < ksize; off += 0x400000ULL) {
        pd[(kbase + (UINT32)off) >> 22] = (pbase + (UINT32)off) | PTE_P | PTE_W | PTE_PS;
    }

    /* Framebuffer gets a 4 MiB-aligned alias at 0xF1000000. */
    if (fb_base) {
        UINT32 fb_page = (UINT32)(fb_base & ~0x3FFFFFULL);
        UINT64 pages = (fb_size + 0x3FFFFFULL) >> 22;
        for (UINT64 i = 0; i < pages && i < 8; i++)
            pd[(FB32_ALIAS >> 22) + (UINT32)i] =
                (fb_page + (UINT32)i * 0x400000) | PTE_P | PTE_W | PTE_PS | PTE_PCD | PTE_PWT;
        *fb_virt = FB32_ALIAS + (fb_base & 0x3FFFFFULL);
    } else {
        *fb_virt = 0;
    }
    *pd_out = pd_pa;
    return EFI_SUCCESS;
}
