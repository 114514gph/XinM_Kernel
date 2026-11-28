/* XinM_Kernel - Linux x86_64 ABI personality */
#ifndef XINM_LINUX_H
#define XINM_LINUX_H
#include "types.h"
struct task;
int linux_load_elf(const void *image, size_t size, const char *path, struct task **out);
long linux_syscall_dispatch(void *regs_ptr);
#endif
