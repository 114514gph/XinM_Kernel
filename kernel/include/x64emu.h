#ifndef XINM_X64EMU_H
#define XINM_X64EMU_H
#include "types.h"
int x64emu_run_elf(const void *image, size_t size, int *exit_code);
#endif
