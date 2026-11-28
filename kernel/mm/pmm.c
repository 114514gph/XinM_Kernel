/*
 * XinM_Kernel - physical page allocator (bitmap)
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "spinlock.h"
#include "irq.h"

#define PMM_MAX_PAGES (1ULL << 24)   /* 64 GiB of 4 KiB pages */

static u8  page_bitmap[PMM_MAX_PAGES / 8];
static u64 g_max_pages;
static u64 g_free_pages;
static u64 g_usable_pages;
static u64 g_hint;
static spinlock_t pmm_lock = SPINLOCK_INIT;

static inline int bit_test(u64 i) { return (page_bitmap[i >> 3] >> (i & 7)) & 1; }
static inline void bit_set(u64 i) { page_bitmap[i >> 3] |= (u8)(1u << (i & 7)); }
static inline void bit_clear(u64 i) { page_bitmap[i >> 3] &= (u8)~(1u << (i & 7)); }

static void mark_used(u64 phys, u64 size)
{
    u64 first = phys >> PAGE_SHIFT;
    u64 last = (phys + size + PAGE_SIZE_ - 1) >> PAGE_SHIFT;
    if (last > g_max_pages) last = g_max_pages;
    for (u64 i = first; i < last; i++) {
        if (!bit_test(i)) { bit_set(i); g_free_pages--; }
    }
}

static void mark_free(u64 phys, u64 size)
{
    u64 first = phys >> PAGE_SHIFT;
    u64 last = (phys + size + PAGE_SIZE_ - 1) >> PAGE_SHIFT;
    if (last > g_max_pages) last = g_max_pages;
    for (u64 i = first; i < last; i++) {
        if (bit_test(i)) { bit_clear(i); g_free_pages++; }
    }
}

extern u8 __kernel_start[];
extern u8 __kernel_end[];

void pmm_init(const boot_info_t *bi)
{
    memset(page_bitmap, 0xFF, sizeof(page_bitmap));
    g_free_pages = 0;
    g_usable_pages = 0;
    g_hint = 0;

    xinm_mem_desc_t *d = (xinm_mem_desc_t *)phys_to_virt(bi->memmap_phys);
    u64 highest = 0;
    for (u32 i = 0; i < bi->memmap_count; i++) {
        u64 end = d[i].base + d[i].length;
        if (end > highest) highest = end;
    }
    g_max_pages = highest >> PAGE_SHIFT;
    if (g_max_pages > PMM_MAX_PAGES) g_max_pages = PMM_MAX_PAGES;
#if defined(__i386__)
    if (g_max_pages > (DIRECT_MAP_SIZE >> PAGE_SHIFT))
        g_max_pages = DIRECT_MAP_SIZE >> PAGE_SHIFT;
#endif

    for (u32 i = 0; i < bi->memmap_count; i++) {
        u32 t = d[i].type;
        if (t == XINM_MEM_LOADER_CODE || t == XINM_MEM_LOADER_DATA ||
            t == XINM_MEM_BOOT_CODE || t == XINM_MEM_BOOT_DATA ||
            t == XINM_MEM_CONVENTIONAL) {
            u64 first = d[i].base >> PAGE_SHIFT;
            u64 last = (d[i].base + d[i].length + PAGE_SIZE_ - 1) >> PAGE_SHIFT;
            if (last > g_max_pages) last = g_max_pages;
            if (last > first) g_usable_pages += last - first;
            mark_free(d[i].base, d[i].length);
        }
    }

    /* Reserve firmware-critical and kernel-owned regions. */
    mark_used(0, 0x100000);
    mark_used(bi->kernel_phys, bi->kernel_size + 0x200000);
    mark_used(bi->memmap_phys, (u64)bi->memmap_count * sizeof(xinm_mem_desc_t) + PAGE_SIZE_);
    mark_used((u64)(uintptr_t)bi, PAGE_SIZE_);
    if (bi->fb_phys && bi->fb_width && bi->fb_height)
        mark_used(bi->fb_phys, (u64)bi->fb_pitch * bi->fb_height);
    if (bi->rsdp_phys) mark_used(bi->rsdp_phys, PAGE_SIZE_);
    if (bi->initrd_phys) mark_used(bi->initrd_phys, bi->initrd_size + PAGE_SIZE_);
    if (bi->stack_top)
        mark_used(bi->stack_top - DIRECT_MAP_BASE - 16 * PAGE_SIZE_, 16 * PAGE_SIZE_);
}

void pmm_mark_used_external(u64 phys, u64 size)
{
    irq_flags_t f = irq_save();
    spin_lock(&pmm_lock);
    mark_used(phys, size);
    spin_unlock(&pmm_lock);
    irq_restore(f);
}

void arch_reserve_page_tables(void);

void pmm_init_finalize(void)
{
    arch_reserve_page_tables();
    kprintf("[pmm] %llu MiB managed, %llu KiB free (%llu pages)\n",
            (unsigned long long)(g_max_pages * PAGE_SIZE_ / 1024 / 1024),
            (unsigned long long)(g_free_pages * PAGE_SIZE_ / 1024),
            (unsigned long long)g_free_pages);
}

static u64 bitmap_find_free_run(u64 n)
{
    if (!n) return 0;
    if (n > g_free_pages) return 0;
    u64 start = g_hint;
    if (start >= g_max_pages) start = 0;
    u64 run = 0, run_start = 0;
    for (u64 i = start; i < g_max_pages; i++) {
        if (!bit_test(i)) {
            if (!run) run_start = i;
            if (++run >= n) { g_hint = i + 1; return run_start; }
        } else {
            run = 0;
        }
    }
    if (start) {
        run = 0;
        for (u64 i = 0; i < start; i++) {
            if (!bit_test(i)) {
                if (!run) run_start = i;
                if (++run >= n) { g_hint = i + 1; return run_start; }
            } else run = 0;
        }
    }
    return 0;
}

u64 pmm_alloc_pages(u32 n)
{
    if (!n || n > 1024) return 0;
    irq_flags_t f = irq_save();
    spin_lock(&pmm_lock);
    u64 first = bitmap_find_free_run(n);
    if (first) {
        for (u32 i = 0; i < n; i++) bit_set(first + i);
        g_free_pages -= n;
    }
    spin_unlock(&pmm_lock);
    irq_restore(f);
    return first ? first * PAGE_SIZE_ : 0;
}

u64 pmm_alloc_page(void)
{
    return pmm_alloc_pages(1);
}

u64 pmm_alloc_pages_zeroed(u32 n)
{
    u64 p = pmm_alloc_pages(n);
    if (p) memset(phys_to_virt(p), 0, (size_t)n * PAGE_SIZE_);
    return p;
}

void pmm_free_pages(u64 phys, u32 n)
{
    if (!n || (phys >> PAGE_SHIFT) >= g_max_pages) return;
    irq_flags_t f = irq_save();
    spin_lock(&pmm_lock);
    u64 first = phys >> PAGE_SHIFT;
    for (u32 i = 0; i < n && first + i < g_max_pages; i++) {
        if (bit_test(first + i)) { bit_clear(first + i); g_free_pages++; }
    }
    if (first < g_hint) g_hint = first;
    spin_unlock(&pmm_lock);
    irq_restore(f);
}

void pmm_free_page(u64 phys)
{
    pmm_free_pages(phys, 1);
}

void pmm_stats(u64 *total, u64 *free_pages, u64 *used)
{
    if (total) *total = g_usable_pages;
    if (free_pages) *free_pages = g_free_pages;
    if (used) *used = g_usable_pages - g_free_pages;
}

u64 pmm_total_pages(void) { return g_max_pages; }
u64 pmm_free_pages_count(void) { return g_free_pages; }
