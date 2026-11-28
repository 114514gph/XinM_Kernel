/*
 * XinM_Kernel - formatted kernel output
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#ifndef XINM_KPRINTF_H
#define XINM_KPRINTF_H

#include "types.h"

void kprintf(const char *fmt, ...);
int  ksnprintf(char *buf, size_t size, const char *fmt, ...);
void kvprintf(const char *fmt, __builtin_va_list ap);
void kpanic(const char *fmt, ...) NORETURN;
void kassert_fail(const char *expr, const char *file, int line) NORETURN;

#define KASSERT(x) do { if (!(x)) kassert_fail(#x, __FILE__, __LINE__); } while (0)
#define PANIC(fmt, ...) kpanic(fmt, ##__VA_ARGS__)

#endif
