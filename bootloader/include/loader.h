/*
 * XinM_Kernel - bootloader internal interfaces
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#ifndef XINM_LOADER_H
#define XINM_LOADER_H

#include "uefi.h"
#include "../../include/bootinfo.h"

#define XINM_KERNEL_DIR  L"\\EFI\\XinM"
#define XINM_CFG_PATH    L"\\EFI\\XinM\\xinm.cfg"

void  loader_init(EFI_SYSTEM_TABLE *st);
EFI_SYSTEM_TABLE *loader_st(void);

void  loader_memzero(void *p, UINTN n);
void  loader_memcpy(void *dst, const void *src, UINTN n);
int   loader_memcmp(const void *a, const void *b, UINTN n);

void  loader_print(const char *s);
void  loader_console_enable(int on);
void  loader_set_serial_hook(void (*fn)(const char *s));
void  loader_print_w(const CHAR16 *s);
void  loader_print_hex(UINT64 v);
void  loader_print_dec(UINT64 v);
void  loader_panic(const char *msg);
void  loader_stage(const char *name);

/* Optional graphics splash implementations.  The weak default is a no-op. */
void  boot_splash_progress(unsigned stage, unsigned total);
EFI_STATUS boot_splash_init(EFI_SYSTEM_TABLE *st, EFI_FILE_PROTOCOL *root,
                            const boot_info_t *bi);
void  xinm_serial_init(void);
void  xinm_serial_puts(const char *s);

EFI_STATUS loader_open_root(EFI_SYSTEM_TABLE *st, EFI_HANDLE image, EFI_FILE_PROTOCOL **root);
EFI_STATUS loader_read_file(EFI_FILE_PROTOCOL *root, const CHAR16 *path,
                            void **buffer, UINTN *size, EFI_PHYSICAL_ADDRESS *phys);
EFI_STATUS loader_alloc_pages(UINTN pages, EFI_PHYSICAL_ADDRESS *addr);
EFI_STATUS loader_alloc_pool(UINTN size, void **buf);
void       loader_free_pool(void *buf);
UINTN      loader_page_align(UINTN v);

/* ELF loading.  Returns the virtual base and physical base. */
typedef struct {
    UINT64 entry;
    UINT64 vbase;
    UINT64 pbase;
    UINT64 image_size;
    UINT64 phdr_off;
    UINT16 phnum;
    UINT16 phentsize;
} elf_image_t;

EFI_STATUS elf_load(EFI_FILE_PROTOCOL *root, const CHAR16 *path, int is_64,
                    elf_image_t *out);

/* Convert UEFI memory map to xinm_mem_desc_t array (allocated in pool). */
EFI_STATUS loader_make_memmap(EFI_SYSTEM_TABLE *st, xinm_mem_desc_t **out,
                              UINT32 *count);
UINT64 loader_get_rsdp(EFI_SYSTEM_TABLE *st);
EFI_STATUS loader_make_memmap_ex(EFI_SYSTEM_TABLE *st, void *raw_buf, UINTN raw_size,
                                 xinm_mem_desc_t *desc_buf, UINT32 *count, UINTN *map_key);

/* Per-arch entry */
void arch_boot_kernel(EFI_SYSTEM_TABLE *st, elf_image_t *kernel,
                      boot_info_t *bi, UINT64 stack_top);
EFI_STATUS arch_setup_page_tables(EFI_SYSTEM_TABLE *st, elf_image_t *kernel,
                                   EFI_PHYSICAL_ADDRESS fb_base, UINT64 *fb_virt);

/* IA32 long-mode promotion (implemented in ia32/longmode.c) */
int  ia32_cpu_has_long_mode(void);
void ia32_enter_long_mode_and_jump(UINT64 entry, UINT64 stack_top,
                                   UINT64 bootinfo_phys);

/* Shared map builder helpers (arch-specific) */
EFI_STATUS map_kernel_and_identity(EFI_SYSTEM_TABLE *st, elf_image_t *kernel,
                                   EFI_PHYSICAL_ADDRESS fb_base,
                                   UINT64 *fb_virt,
                                   EFI_PHYSICAL_ADDRESS *pml4_out);

#endif
