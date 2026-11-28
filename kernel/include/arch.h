/*
 * XinM_Kernel - architecture constants and portability glue
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#ifndef XINM_ARCH_H
#define XINM_ARCH_H

#include "types.h"
#include "../../include/bootinfo.h"

#if defined(__x86_64__)
#define XINM_ARCH_STR   "x86_64"
#define XINM_ARCH_ID    XINM_ARCH_X86_64
#define DIRECT_MAP_BASE 0xFFFF800000000000ULL
#define KERNEL_VBASE    0xFFFFFFFF80000000ULL
#define USER_LIMIT      0x0000800000000000ULL
#define PAGE_SIZE       4096ULL
#define ARCH_HAS_PS2    1
#define ARCH_HAS_PCI    1
#define ARCH_HAS_ACPI   1
#elif defined(__i386__)
#define XINM_ARCH_STR   "i686"
#define XINM_ARCH_ID    XINM_ARCH_I686
#define DIRECT_MAP_BASE 0xE0000000U
#define DIRECT_MAP_SIZE 0x20000000U  /* 512 MiB physical window */
#define KERNEL_VBASE    0xC0000000U
#define USER_LIMIT      0xB0000000U
#define PAGE_SIZE       4096ULL
#define ARCH_HAS_PS2    1
#define ARCH_HAS_PCI    1
#define ARCH_HAS_ACPI   1
#elif defined(__aarch64__)
#define XINM_ARCH_STR   "arm64"
#define XINM_ARCH_ID    XINM_ARCH_ARM64
#define DIRECT_MAP_BASE 0xFFFF800000000000ULL
#define KERNEL_VBASE    0xFFFF000000000000ULL
#define USER_LIMIT      0x0000800000000000ULL
#define PAGE_SIZE       4096ULL
#define ARCH_HAS_PS2    0
#define ARCH_HAS_PCI    1
#define ARCH_HAS_ACPI   1
#else
#error "Unsupported architecture"
#endif

#define VERSION_STRING  "0.3.0"
#define CODENAME_STRING "Nexus"

static inline void *phys_to_virt(u64 phys)
{
    return (void *)(uintptr_t)(phys + DIRECT_MAP_BASE);
}

static inline u64 virt_to_phys(const void *virt)
{
    return (u64)(uintptr_t)virt - DIRECT_MAP_BASE;
}

#endif
