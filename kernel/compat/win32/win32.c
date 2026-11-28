/*
 * XinM_Kernel - minimal Win32/Win64 PE personality
 *
 * This is a PE32+ loader plus a small kernel32/ntdll-style import shim.
 * It is deliberately a separate compatibility version line: it does not
 * pretend to implement the full Win32 API, but it does load and execute real
 * PE32+ console binaries and resolve the imports they actually use.
 */
#include "win32.h"
#if defined(__x86_64__)
#include "x86_setup.h"
#include "mm.h"
#include "sched.h"
#include "vfs.h"
#include "string.h"
#include "kprintf.h"
#include "timer.h"

long sys_write(int fd, const void *buf, size_t len);
long sys_read(int fd, void *buf, size_t len);
long sys_mmap(u64 addr, u64 len, u64 prot);

#define WIN_STUB_BASE 0x00007FFF00000000ULL
#define WIN_STACK_TOP 0x00007FFFFFF000ULL
#define WIN_STACK_PAGES 24

static u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 rd64(const u8 *p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }

/* Win32 import IDs; the user-side stubs put this in EAX. */
#define W_GET_STD_HANDLE 1
#define W_WRITE_FILE 2
#define W_READ_FILE 3
#define W_EXIT_PROCESS 4
#define W_GET_LAST_ERROR 5
#define W_SLEEP 6
#define W_GET_TICK_COUNT 7
#define W_VIRTUAL_ALLOC 8
#define W_VIRTUAL_FREE 9
#define W_LOAD_LIBRARY 10
#define W_GET_PROC_ADDRESS 11
#define W_GET_COMMAND_LINE 12
#define W_UNKNOWN 0xFFFF

struct import_name { const char *name; u16 id; };

static const struct import_name g_imports[] = {
    { "GetStdHandle", W_GET_STD_HANDLE },
    { "WriteFile", W_WRITE_FILE },
    { "ReadFile", W_READ_FILE },
    { "ExitProcess", W_EXIT_PROCESS },
    { "GetLastError", W_GET_LAST_ERROR },
    { "SetLastError", W_UNKNOWN },
    { "Sleep", W_SLEEP },
    { "GetTickCount", W_GET_TICK_COUNT },
    { "GetTickCount64", W_GET_TICK_COUNT },
    { "VirtualAlloc", W_VIRTUAL_ALLOC },
    { "VirtualFree", W_VIRTUAL_FREE },
    { "LoadLibraryA", W_LOAD_LIBRARY },
    { "LoadLibraryW", W_LOAD_LIBRARY },
    { "GetProcAddress", W_GET_PROC_ADDRESS },
    { "GetCommandLineA", W_GET_COMMAND_LINE },
    { "GetCommandLineW", W_GET_COMMAND_LINE },
    { 0, 0 }
};

static u16 import_id(const char *name)
{
    for (int i = 0; g_imports[i].name; i++)
        if (strcmp(g_imports[i].name, name) == 0) return g_imports[i].id;
    return W_UNKNOWN;
}

static int map_user_pages(u64 cr3, u64 start, u64 size, u64 flags)
{
    start &= ~4095ULL;
    size = (size + 4095) & ~4095ULL;
    for (u64 va = start; va < start + size; va += 4096) {
        u64 phys = pmm_alloc_pages_zeroed(1);
        if (!phys) return -1;
        if (vmm_map_page(cr3, va, phys, flags) < 0) return -1;
    }
    return 0;
}

static int copy_to_user(u64 cr3, u64 va, const u8 *src, u64 len)
{
    while (len) {
        u64 page = va & ~4095ULL;
        u64 off = va & 4095ULL;
        u64 phys = vmm_get_page(cr3, page);
        if (!phys) return -1;
        u64 take = 4096 - off;
        if (take > len) take = len;
        memcpy((u8 *)phys_to_virt(phys) + off, src, take);
        src += take; va += take; len -= take;
    }
    return 0;
}

static u32 rva_to_off(const u8 *base, u16 nsect, const u8 *sh, u32 rva, u32 headers)
{
    if (rva < headers) return rva;
    for (u16 i = 0; i < nsect; i++) {
        const u8 *s = sh + (u64)i * 40;
        u32 vsize = rd32(s + 8), vaddr = rd32(s + 12), rawsize = rd32(s + 16), rawptr = rd32(s + 20);
        u32 span = vsize > rawsize ? vsize : rawsize;
        if (rva >= vaddr && rva < vaddr + span)
            return rawptr + (rva - vaddr);
    }
    return rva;
}

static u64 stub_at(u64 cr3, u16 id, u32 *next)
{
    u32 n = ++*next;
    u64 va = WIN_STUB_BASE + (u64)n * 16;
    u64 phys = vmm_get_page(cr3, va);
    if (!phys) return 0;
    u8 *p = (u8 *)phys_to_virt(phys);
    p[0] = 0xB8; p[1] = (u8)id; p[2] = (u8)(id >> 8); p[3] = 0; p[4] = 0;
    p[5] = 0xCD; p[6] = 0x82; p[7] = 0xC3;
    return (u64)(va);
}

int win32_load_pe(const void *image, size_t size, const char *path, struct task **out)
{
    (void)path;
    if (!image || size < 0x40) return -1;
    const u8 *base = image;
    u32 pe = rd32(base + 0x3C);
    if (pe + 24 > size || memcmp(base + pe, "PE\0\0", 4) != 0) { kprintf("[win32] bad PE signature\n"); return -1; }
    u16 machine = rd16(base + pe + 4);
    u16 nsect = rd16(base + pe + 6);
    u16 optsz = rd16(base + pe + 20);
    if (machine != 0x8664) { kprintf("[win32] not x86_64 PE\n"); return -1; }
    const u8 *opt = base + pe + 24;
    if (optsz < 128 || rd16(opt) != 0x20B) { kprintf("[win32] not PE32+\n"); return -1; }
    u32 entry_rva = rd32(opt + 16);
    u64 image_base = rd64(opt + 24);
    u32 size_image = rd32(opt + 56);
    u32 size_headers = rd32(opt + 60);
    u32 import_rva = rd32(opt + 120);
    u32 import_size = rd32(opt + 124);
    (void)import_size;
    if (!size_image || image_base + size_image >= 0x0000800000000000ULL) {
        kprintf("[win32] bad image base/size\n"); return -1;
    }
    kprintf("[win32] PE32+ base=%llx entry=%x size=%x imports=%x/%x\n",
            (unsigned long long)image_base, entry_rva, size_image, import_rva, import_size);

    u64 cr3 = vmm_new_address_space();
    if (!cr3) return -1;
    if (map_user_pages(cr3, image_base, size_image, PTE_PRESENT | PTE_USER | PTE_WRITE) != 0) return -1;
    if (copy_to_user(cr3, image_base, base, size_headers > size ? size : size_headers) != 0) return -1;

    const u8 *sh = opt + optsz;
    for (u16 i = 0; i < nsect; i++) {
        const u8 *s = sh + (u64)i * 40;
        u32 vsize = rd32(s + 8), vaddr = rd32(s + 12), rawsize = rd32(s + 16), rawptr = rd32(s + 20);
        if (rawsize && rawptr + rawsize <= size && vsize) {
            u64 dst = image_base + vaddr;
            if (copy_to_user(cr3, dst, base + rawptr, rawsize) != 0) return -1;
        }
    }

    u32 stub_next = 0;
    map_user_pages(cr3, WIN_STUB_BASE, 4096, PTE_PRESENT | PTE_USER | PTE_WRITE);
    if (import_rva) {
        u32 import_off = rva_to_off(base, nsect, sh, import_rva, size_headers);
        const u8 *desc = base + import_off;
        kprintf("[win32] import desc rva=%x off=%x first=%x\n", import_rva, import_off, rd32(base + import_off + 16));
        for (int di = 0; di < 64; di++, desc += 20) {
            u32 name_rva = rd32(desc + 12), first_thunk = rd32(desc + 16);
            if (!name_rva && !first_thunk) break;
            if (!name_rva || !first_thunk) continue;
            const char *dll = (const char *)(base + rva_to_off(base, nsect, sh, name_rva, size_headers));
            kprintf("[win32] import dll %s\n", dll);
            for (u32 ti = 0; ti < 4096; ti++) {
                u64 thunk_va = image_base + first_thunk + (u64)ti * 8;
                u64 thunk_page = thunk_va & ~4095ULL;
                u64 phys = vmm_get_page(cr3, thunk_page);
                if (!phys) break;
                u64 thunk = rd64((u8 *)phys_to_virt(phys) + (thunk_va & 4095));
                if (!thunk) break;
                u16 id = W_UNKNOWN;
                if (!(thunk & 0x8000000000000000ULL)) {
                    u32 nameoff = rva_to_off(base, nsect, sh, (u32)thunk, size_headers);
                    const char *fname = (const char *)(base + nameoff + 2);
                    kprintf("[win32]   thunk=%llx nameoff=%x\n", (unsigned long long)thunk, nameoff);
                    id = import_id(fname);
                    kprintf("[win32]   import %s id=%u\n", fname, id);
                }
                u64 stub = stub_at(cr3, id, &stub_next);
                u64 iat_phys = vmm_get_page(cr3, thunk_page);
                if (!iat_phys) return -1;
                u64 *iat = (u64 *)((u8 *)phys_to_virt(iat_phys) + (thunk_va & 4095));
                *iat = stub;
            }
        }
    }

    u64 stack_top = WIN_STACK_TOP;
    u64 stack_base = stack_top - (u64)WIN_STACK_PAGES * 4096;
    if (map_user_pages(cr3, stack_base, (u64)WIN_STACK_PAGES * 4096,
                       PTE_PRESENT | PTE_USER | PTE_WRITE | PTE_NX) != 0) return -1;
    u8 zero[8] = {0};
    if (copy_to_user(cr3, stack_top - 8, zero, 8) != 0) return -1;

    struct task *t = task_create_user("win32", cr3, image_base + entry_rva, stack_top - 8, 4);
    if (!t) return -1;
    t->user_stack = stack_top - 8;
    t->brk_start = image_base + size_image;
    t->brk_end = image_base + size_image;
    t->heap_top = image_base + size_image;
    if (out) *out = t;
    return 0;
}

static u64 win_arg(struct x86_regs *r, int n)
{
    switch (n) { case 1: return r->rcx; case 2: return r->rdx; case 3: return r->r8; case 4: return r->r9; default: return 0; }
}

long win32_syscall_dispatch(void *regs_ptr)
{
    struct x86_regs *r = (struct x86_regs *)regs_ptr;
    u64 id = r->rax;
    long ret = 0;
    switch (id) {
    case W_GET_STD_HANDLE: {
        long which = (long)win_arg(r, 1);
        ret = (which == -11) ? 1 : (which == -12) ? 0 : 2;
        break;
    }
    case W_WRITE_FILE: {
        u64 h = win_arg(r, 1), buf = win_arg(r, 2), len = win_arg(r, 3), written = win_arg(r, 4);
        if (written) *(u32 *)(uintptr_t)written = (u32)len;
        if (h == 1 || h == 2) ret = sys_write(1, (const void *)buf, (size_t)len);
        else ret = 0;
        break;
    }
    case W_READ_FILE: {
        u64 buf = win_arg(r, 2), len = win_arg(r, 3);
        ret = sys_read(0, (void *)buf, (size_t)len);
        break;
    }
    case W_EXIT_PROCESS: task_exit((int)win_arg(r, 1)); break;
    case W_GET_LAST_ERROR: ret = 0; break;
    case W_SLEEP: task_sleep_ms(win_arg(r, 1)); ret = 0; break;
    case W_GET_TICK_COUNT: ret = (long)timer_ms(); break;
    case W_VIRTUAL_ALLOC: ret = sys_mmap(0, win_arg(r, 2), 3); break;
    case W_VIRTUAL_FREE: ret = 0; break;
    case W_LOAD_LIBRARY: case W_GET_PROC_ADDRESS: case W_GET_COMMAND_LINE: ret = 0; break;
    default:
        kprintf("[win32] unimplemented import id=%llu\n", (unsigned long long)id);
        ret = 0;
        break;
    }
    r->rax = (u64)ret;
    return ret;
}
#else
int win32_load_pe(const void *image, size_t size, const char *path, struct task **out)
{ (void)image; (void)size; (void)path; (void)out; return -1; }
long win32_syscall_dispatch(void *regs_ptr) { (void)regs_ptr; return 0; }
#endif
