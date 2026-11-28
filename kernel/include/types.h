/*
 * XinM_Kernel - base types
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#ifndef XINM_TYPES_H
#define XINM_TYPES_H

typedef unsigned char       u8;
typedef signed char         i8;
typedef unsigned short      u16;
typedef signed short        i16;
typedef unsigned int        u32;
typedef signed int          i32;
typedef unsigned long long  u64;
typedef signed long long    i64;

typedef __SIZE_TYPE__       size_t;
typedef __PTRDIFF_TYPE__    ptrdiff_t;
typedef long                ssize_t;
typedef unsigned long       uintptr_t;

typedef _Bool               bool;
#define true  1
#define false 0
#define NULL  ((void *)0)

#define PACKED      __attribute__((packed))
#define ALIGNED(x)  __attribute__((aligned(x)))
#define NORETURN    __attribute__((noreturn))
#define UNUSED      __attribute__((unused))
#define INLINE      static inline __attribute__((always_inline))
#define NOINLINE    __attribute__((noinline))
#define SECTION(x)  __attribute__((section(x)))

#define offsetof(t, m) __builtin_offsetof(t, m)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ALIGN_UP(v, a)   (((v) + ((a) - 1)) & ~((a) - 1))
#define ALIGN_DOWN(v, a) ((v) & ~((a) - 1))
#define IS_ALIGNED(v, a) (((v) & ((a) - 1)) == 0)

#define BIT(n) (1ULL << (n))

#endif
