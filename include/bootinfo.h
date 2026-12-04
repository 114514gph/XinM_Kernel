/*
 * XinM_Kernel - shared boot information ABI
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 *
 * This header is consumed by both the self-developed UEFI bootloader and
 * every architecture port of the kernel.  Keep the layout packed and
 * architecture independent: the bootloader is compiled with clang/COFF
 * (Windows ABI) while the kernel is compiled with GCC/ELF.
 */
#ifndef XINM_BOOTINFO_H
#define XINM_BOOTINFO_H

#define XINM_BOOT_MAGIC   0x58494E4D4F53424FULL  /* "XINMOSBO" */
#define XINM_BOOT_VERSION 1

/* boot_info_t.reserved flags */
#define XINM_BOOT_FLAG_SPLASH 0x00000001u

/* Architecture ids */
#define XINM_ARCH_X86_64 1
#define XINM_ARCH_I686   2
#define XINM_ARCH_ARM64  3

/* Framebuffer pixel formats (mirrors EFI_GRAPHICS_OUTPUT_BLT_PIXEL layout) */
#define XINM_FB_RGBX8 0
#define XINM_FB_BGRX8 1
#define XINM_FB_BITMASK 2
#define XINM_FB_BLT_ONLY 3

/* UEFI memory types (raw values are passed through) */
#define XINM_MEM_LOADER_CODE       1
#define XINM_MEM_LOADER_DATA       2
#define XINM_MEM_BOOT_CODE         3
#define XINM_MEM_BOOT_DATA         4
#define XINM_MEM_RUNTIME_CODE      5
#define XINM_MEM_RUNTIME_DATA      6
#define XINM_MEM_CONVENTIONAL      7
#define XINM_MEM_UNUSABLE          8
#define XINM_MEM_ACPI_RECLAIM      9
#define XINM_MEM_ACPI_NVS          10
#define XINM_MEM_MMIO              11
#define XINM_MEM_MMIO_PORT         12
#define XINM_MEM_PAL_CODE          13
#define XINM_MEM_PERSISTENT        14

/* One converted memory descriptor.  Physical addresses, no virtual mapping. */
typedef struct {
    unsigned long long base;
    unsigned long long length;
    unsigned int type;
    unsigned int attribute;
} __attribute__((packed)) xinm_mem_desc_t;

/*
 * Boot information handed to the kernel entry point.
 *
 * x86_64 : RDI = physical address of this structure, RSI = stack top (VA)
 * i686   : ESI = physical address of this structure, EDX = stack top (VA)
 * arm64  : X0  = physical address of this structure, X1  = stack top (VA)
 *
 * All addresses named *_phys are physical.  The kernel accesses them through
 * its direct map.  fb_virt is the virtual address the bootloader already
 * established for the framebuffer (also equals direct map + phys).
 */
typedef struct {
    unsigned long long magic;
    unsigned int version;
    unsigned int size;
    unsigned int arch;
    unsigned int cpu_count_hint;

    unsigned long long kernel_phys;
    unsigned long long kernel_virt;
    unsigned long long kernel_size;
    unsigned long long kernel_entry;

    unsigned long long memmap_phys;      /* array of xinm_mem_desc_t */
    unsigned int memmap_count;
    unsigned int memmap_desc_size;

    unsigned long long fb_phys;
    unsigned long long fb_virt;
    unsigned int fb_width;
    unsigned int fb_height;
    unsigned int fb_pitch;               /* bytes per scanline */
    unsigned int fb_bpp;
    unsigned int fb_format;

    unsigned long long rsdp_phys;        /* ACPI RSDP, 0 if absent */
    unsigned long long initrd_phys;      /* init ELF image, 0 if absent */
    unsigned long long initrd_size;

    unsigned long long stack_top;
    unsigned long long cmdline_phys;

    /* Platform hints for early console before ACPI/DT parsing */
    unsigned long long uart_phys;
    unsigned int uart_type;              /* 0 none, 1 16550, 2 PL011 */
    unsigned int uart_irq;

    unsigned long long load_base;        /* physical base of kernel image */
    unsigned long long loader_cookie;    /* arch specific */
    unsigned int secure_boot;            /* 1 if UEFI Secure Boot active */
    unsigned int reserved;
} __attribute__((packed)) boot_info_t;

#endif /* XINM_BOOTINFO_H */
