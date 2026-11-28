/*
 * XinM_Kernel - ARM64 initial page tables for the UEFI loader
 *
 * 4 KiB granule, 48-bit VA split (T0SZ=T1SZ=16).  TTBR0 carries a flat
 * identity map for firmware/RAM while TTBR1 carries the kernel high-half
 * mapping and the direct physical map.
 */
#include "../include/loader.h"

#define PTE_VALID   (1ULL << 0)
#define PTE_TABLE   (1ULL << 1)
#define PTE_BLOCK   (0ULL << 1)
#define PTE_AF      (1ULL << 10)
#define PTE_SH_INNER (3ULL << 8)
#define PTE_ATTR_NORMAL (0ULL << 2)
#define PTE_ATTR_DEVICE (1ULL << 2)
#define PTE_AP_RW_EL1 (0ULL << 6)
#define PTE_PXN     (1ULL << 54)
#define PTE_UXN     (1ULL << 55)

#define TABLE_PAGES 1

static UINT64 g_ttbr0_l0, g_ttbr1_l0;

static void zero_page(UINT64 pa)
{
    loader_memzero((void *)(UINTN)pa, 4096);
}

static UINT64 alloc_table(void)
{
    EFI_PHYSICAL_ADDRESS a = 0;
    EFI_STATUS s = loader_alloc_pages(1, &a);
    if (EFI_ERROR(s)) return 0;
    zero_page((UINT64)a);
    return (UINT64)a;
}

static UINT64 *table_ptr(UINT64 pa)
{
    return (UINT64 *)(UINTN)pa;
}

/* Map one 2 MiB block under an arbitrary 4-level table. */
static int map_2m(UINT64 l0_pa, UINT64 va, UINT64 pa, UINT64 attr)
{
    UINT64 i0 = (va >> 39) & 0x1FF;
    UINT64 i1 = (va >> 30) & 0x1FF;
    UINT64 i2 = (va >> 21) & 0x1FF;
    UINT64 *l0 = table_ptr(l0_pa);
    if (!(l0[i0] & PTE_VALID)) {
        UINT64 t = alloc_table();
        if (!t) return -1;
        l0[i0] = t | PTE_VALID | PTE_TABLE;
    }
    UINT64 *l1 = table_ptr(l0[i0] & 0x0000FFFFFFFFF000ULL);
    if (!(l1[i1] & PTE_VALID)) {
        UINT64 t = alloc_table();
        if (!t) return -1;
        l1[i1] = t | PTE_VALID | PTE_TABLE;
    }
    UINT64 *l2 = table_ptr(l1[i1] & 0x0000FFFFFFFFF000ULL);
    l2[i2] = (pa & 0x0000FFFFFFE00000ULL) | attr | PTE_VALID | PTE_AF |
             PTE_SH_INNER | PTE_ATTR_NORMAL | PTE_AP_RW_EL1;
    return 0;
}

/* Map a 1 GiB identity block under TTBR0. */
static int map_1g(UINT64 l0_pa, UINT64 va, UINT64 pa, UINT64 attr)
{
    UINT64 i0 = (va >> 39) & 0x1FF;
    UINT64 i1 = (va >> 30) & 0x1FF;
    UINT64 *l0 = table_ptr(l0_pa);
    if (!(l0[i0] & PTE_VALID)) {
        UINT64 t = alloc_table();
        if (!t) return -1;
        l0[i0] = t | PTE_VALID | PTE_TABLE;
    }
    UINT64 *l1 = table_ptr(l0[i0] & 0x0000FFFFFFFFF000ULL);
    l1[i1] = (pa & 0x0000FFFFC0000000ULL) | attr | PTE_VALID | PTE_AF |
             PTE_SH_INNER | PTE_AP_RW_EL1;
    return 0;
}

EFI_STATUS arm64_setup_pages(elf_image_t *kernel, UINT64 fb_base,
                             UINT64 *fb_virt, UINT64 *ttbr0_out,
                             UINT64 *ttbr1_out)
{
    EFI_PHYSICAL_ADDRESS a = 0;
    EFI_STATUS s;

    g_ttbr0_l0 = 0;
    g_ttbr1_l0 = 0;

    s = loader_alloc_pages(1, &a);
    if (EFI_ERROR(s)) return s;
    g_ttbr0_l0 = (UINT64)a;
    zero_page(g_ttbr0_l0);

    s = loader_alloc_pages(1, &a);
    if (EFI_ERROR(s)) return s;
    g_ttbr1_l0 = (UINT64)a;
    zero_page(g_ttbr1_l0);

    /* Identity: 0..1 GiB device, 1..4 GiB normal RAM. */
    for (UINT64 g = 0; g < 4; g++) {
        UINT64 attr = (g == 0) ? PTE_ATTR_DEVICE : PTE_ATTR_NORMAL;
        if (map_1g(g_ttbr0_l0, g << 30, g << 30, attr) < 0)
            return EFI_OUT_OF_RESOURCES;
    }

    /* Kernel high-half: cover the image with 2 MiB blocks. */
    UINT64 kstart = kernel->vbase & ~0x1FFFFFULL;
    UINT64 kend = (kernel->vbase + kernel->image_size + 0x1FFFFFULL) & ~0x1FFFFFULL;
    UINT64 kphys = kernel->pbase & ~0x1FFFFFULL;
    for (UINT64 va = kstart; va < kend; va += 0x200000ULL)
        if (map_2m(g_ttbr1_l0, va, kphys + (va - kstart), 0) < 0)
            return EFI_OUT_OF_RESOURCES;

    /* Direct map: 4 GiB of physical memory at 0xFFFF800000000000. */
    for (UINT64 g = 0; g < 4; g++) {
        if (map_1g(g_ttbr1_l0, 0xFFFF800000000000ULL + (g << 30),
                   g << 30, PTE_ATTR_NORMAL) < 0)
            return EFI_OUT_OF_RESOURCES;
    }

    if (fb_virt) *fb_virt = fb_base ? (0xFFFF800000000000ULL + fb_base) : 0;
    *ttbr0_out = g_ttbr0_l0;
    *ttbr1_out = g_ttbr1_l0;
    return EFI_SUCCESS;
}
