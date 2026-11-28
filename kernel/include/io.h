/*
 * XinM_Kernel - port I/O (x86) and MMIO helpers
 */
#ifndef XINM_IO_H
#include "types.h"

#if defined(__x86_64__) || defined(__i386__)
static inline void outb(u16 port, u8 v) { __asm__ volatile ("outb %0, %1" :: "a"(v), "Nd"(port)); }
static inline u8  inb(u16 port) { u8 v; __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outw(u16 port, u16 v) { __asm__ volatile ("outw %0, %1" :: "a"(v), "Nd"(port)); }
static inline u16 inw(u16 port) { u16 v; __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outl(u16 port, u32 v) { __asm__ volatile ("outl %0, %1" :: "a"(v), "Nd"(port)); }
static inline u32 inl(u16 port) { u32 v; __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void io_wait(void) { outb(0x80, 0); }
#else
static inline void outb(u16 port, u8 v) { (void)port; (void)v; }
static inline u8  inb(u16 port) { (void)port; return 0; }
static inline void outw(u16 port, u16 v) { (void)port; (void)v; }
static inline u16 inw(u16 port) { (void)port; return 0; }
static inline void outl(u16 port, u32 v) { (void)port; (void)v; }
static inline u32 inl(u16 port) { (void)port; return 0; }
static inline void io_wait(void) { }
#endif

static inline u8 mmio_read8(u64 addr) { return *(volatile u8 *)(uintptr_t)addr; }
static inline u16 mmio_read16(u64 addr) { return *(volatile u16 *)(uintptr_t)addr; }
static inline u32 mmio_read32(u64 addr) { return *(volatile u32 *)(uintptr_t)addr; }
static inline u64 mmio_read64(u64 addr) { return *(volatile u64 *)(uintptr_t)addr; }
static inline void mmio_write8(u64 addr, u8 v) { *(volatile u8 *)(uintptr_t)addr = v; }
static inline void mmio_write16(u64 addr, u16 v) { *(volatile u16 *)(uintptr_t)addr = v; }
static inline void mmio_write32(u64 addr, u32 v) { *(volatile u32 *)(uintptr_t)addr = v; }
static inline void mmio_write64(u64 addr, u64 v) { *(volatile u64 *)(uintptr_t)addr = v; }

#define XINM_IO_H
#endif
