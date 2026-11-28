/*
 * XinM_Kernel - physical / virtual memory management
 */
#ifndef XINM_MM_H
#define XINM_MM_H

#include "types.h"
#include "arch.h"
#include "boot.h"

#define PAGE_SHIFT 12
#define PAGE_SIZE_ 4096ULL
#define PAGE_MASK  (~(PAGE_SIZE_ - 1))

/* PMM */
void  pmm_init(const boot_info_t *bi);
void  pmm_init_finalize(void);
void  pmm_mark_used_external(u64 phys, u64 size);
u64   pmm_alloc_page(void);
u64   pmm_alloc_pages(u32 n);
u64   pmm_alloc_pages_zeroed(u32 n);
void  pmm_free_page(u64 phys);
void  pmm_free_pages(u64 phys, u32 n);
u64   pmm_total_pages(void);
u64   pmm_free_pages_count(void);
void  pmm_stats(u64 *total, u64 *free, u64 *used);

/* VMM */
void  vmm_init(void);
void  vmm_switch(u64 pml4_phys);
u64   vmm_kernel_pml4(void);
u64   vmm_new_address_space(void);
void  vmm_destroy_address_space(u64 pml4_phys);
int   vmm_map_page(u64 pml4_phys, u64 virt, u64 phys, u64 flags);
int   vmm_unmap_page(u64 pml4_phys, u64 virt);
u64   vmm_get_page(u64 pml4_phys, u64 virt);
int   vmm_map_range(u64 pml4_phys, u64 virt, u64 phys, u64 size, u64 flags);
void  vmm_identity_map(u64 pml4_phys, u64 start, u64 end, u64 flags);
int   vmm_copy_kernel_mappings(u64 pml4_phys);

#define PTE_PRESENT 1ULL
#define PTE_WRITE   2ULL
#define PTE_USER    4ULL
#define PTE_PWT     8ULL
#define PTE_PCD     16ULL
#define PTE_ACCESS  32ULL
#define PTE_DIRTY   64ULL
#define PTE_HUGE    128ULL
#define PTE_GLOBAL  256ULL
#define PTE_NX      (1ULL << 63)

/* Heap */
void  heap_init(void);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void *krealloc(void *p, size_t size);
void  kfree(void *p);
void  heap_stats(u64 *used, u64 *free);

#endif
