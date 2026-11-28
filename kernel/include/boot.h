/*
 * XinM_Kernel - early boot context
 */
#ifndef XINM_BOOT_H
#define XINM_BOOT_H

#include "types.h"
#include "arch.h"

extern boot_info_t *g_boot_info;

static inline u64 boot_phys_to_virt(u64 phys) { return phys + DIRECT_MAP_BASE; }

#endif
