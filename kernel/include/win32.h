#ifndef XINM_WIN32_H
#define XINM_WIN32_H
#include "types.h"
struct task;
int win32_load_pe(const void *image, size_t size, const char *path, struct task **out);
long win32_syscall_dispatch(void *regs_ptr);
#endif
