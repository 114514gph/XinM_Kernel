/*
 * XinM_Kernel - Linux x86_64 ABI personality
 *
 * This is a syscall personality and ELF loader for statically linked Linux
 * binaries.  It is intentionally separate from the XinM native ABI: native
 * programs use int 0x80, Linux programs enter through the SYSCALL instruction
 * and are dispatched by vector 0x81.
 */
#include "linux.h"
#if defined(__x86_64__)
#include "x86_setup.h"
#include "mm.h"
#include "sched.h"
#include "vfs.h"
#include "string.h"
#include "kprintf.h"
#include "timer.h"
#include "elfuser.h"

/* Provided by kernel/core/syscall.c (kernel-internal ABI helpers). */
long sys_write(int fd, const void *buf, size_t len);
long sys_read(int fd, void *buf, size_t len);
long sys_open(const char *path, int flags);
long sys_close(int fd);
long sys_lseek(int fd, u64 off, int whence);
long sys_brk(u64 requested);
long sys_mmap(u64 addr, u64 len, u64 prot);
long sys_unlink(const char *path);

#define LINUX_STACK_TOP   0x00007FFFFFF000ULL
#define LINUX_STACK_PAGES 48
#define LINUX_AT_NULL     0
#define LINUX_AT_PHDR     3
#define LINUX_AT_PHENT    4
#define LINUX_AT_PHNUM    5
#define LINUX_AT_PAGESZ   6
#define LINUX_AT_BASE     7
#define LINUX_AT_FLAGS    8
#define LINUX_AT_ENTRY    9
#define LINUX_AT_UID      11
#define LINUX_AT_EUID     12
#define LINUX_AT_GID      13
#define LINUX_AT_EGID     14
#define LINUX_AT_HWCAP    16
#define LINUX_AT_CLKTCK   17
#define LINUX_AT_RANDOM   25

typedef struct {
    u8 e_ident[16];
    u16 e_type, e_machine;
    u32 e_version;
    u64 e_entry, e_phoff, e_shoff;
    u32 e_flags;
    u16 e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Lehdr;
typedef struct {
    u32 p_type, p_flags;
    u64 p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Lphdr;

static u64 user_ptr(u8 *top, u64 stack_top, const void *p)
{
    return stack_top - (u64)(top - (const u8 *)p);
}

#define LPT_LOAD 1
#define LPF_X 1
#define LPF_W 2

static u64 lalign_up(u64 v) { return (v + 4095) & ~4095ULL; }
static u64 lalign_down(u64 v) { return v & ~4095ULL; }

static int copy_to_user_page(u64 cr3, u64 va, const u8 *src, u64 len)
{
    while (len) {
        u64 page = lalign_down(va);
        u64 off = va - page;
        u64 phys = vmm_get_page(cr3, page);
        if (!phys) return -1;
        u64 take = 4096 - off;
        if (take > len) take = len;
        memcpy((u8 *)phys_to_virt(phys) + off, src, take);
        src += take; va += take; len -= take;
    }
    return 0;
}

int linux_load_elf(const void *image, size_t size, const char *path, struct task **out)
{
    if (!image || size < sizeof(Lehdr) || !path) return -1;
    const u8 *base = image;
    const Lehdr *eh = (const Lehdr *)base;
    if (!(eh->e_ident[0] == 0x7f && eh->e_ident[1] == 'E' && eh->e_ident[2] == 'L' &&
          eh->e_ident[3] == 'F' && eh->e_ident[4] == 2)) { kprintf("[linux] not ELF64\n"); return -1; }
    if (eh->e_machine != 62 || eh->e_type != 2) { kprintf("[linux] machine=%u type=%u\n", eh->e_machine, eh->e_type); return -1; }
    if (!eh->e_phnum || eh->e_phentsize < sizeof(Lphdr)) { kprintf("[linux] bad phdr\n"); return -1; }
    if (eh->e_phoff + (u64)eh->e_phnum * eh->e_phentsize > size) { kprintf("[linux] phdr range\n"); return -1; }

    u64 cr3 = vmm_new_address_space();
    if (!cr3) { kprintf("[linux] no address space\n"); return -1; }
    u64 max_end = 0, bias = 0;
    int have_bias = 0;

    for (u16 i = 0; i < eh->e_phnum; i++) {
        const Lphdr *ph = (const Lphdr *)(base + eh->e_phoff + (u64)i * eh->e_phentsize);
        if (ph->p_type != LPT_LOAD || !ph->p_memsz) continue;
        if (ph->p_offset + ph->p_filesz > size) { kprintf("[linux] segment file range\n"); return -1; }
        if (!have_bias) { bias = ph->p_vaddr - ph->p_offset; have_bias = 1; }
        u64 start = lalign_down(ph->p_vaddr);
        u64 end = lalign_up(ph->p_vaddr + ph->p_memsz);
        u64 flags = PTE_PRESENT | PTE_USER;
        if (ph->p_flags & LPF_W) flags |= PTE_WRITE;
        if (!(ph->p_flags & LPF_X)) flags |= PTE_NX;
        for (u64 va = start; va < end; va += 4096) {
            u64 phys = pmm_alloc_pages_zeroed(1);
            if (!phys) { kprintf("[linux] no page\n"); return -1; }
            if (vmm_map_page(cr3, va, phys, flags) < 0) { kprintf("[linux] map failed %llx\n", (unsigned long long)va); return -1; }
            u64 cs = va < ph->p_vaddr ? ph->p_vaddr : va;
            u64 ce = va + 4096;
            u64 fe = ph->p_vaddr + ph->p_filesz;
            if (ce > fe) ce = fe;
            if (cs < ce) {
                u8 *dst = (u8 *)phys_to_virt(phys) + (cs - va);
                memcpy(dst, base + ph->p_offset + (cs - ph->p_vaddr), (size_t)(ce - cs));
            }
        }
        if (end > max_end) max_end = end;
    }
    if (!have_bias) { kprintf("[linux] no load segment\n"); return -1; }

    u64 stack_top = LINUX_STACK_TOP;
    u64 stack_base = stack_top - (u64)LINUX_STACK_PAGES * 4096;
    for (u64 va = stack_base; va < stack_top; va += 4096) {
        u64 phys = pmm_alloc_pages_zeroed(1);
        if (!phys) return -1;
        if (vmm_map_page(cr3, va, phys, PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX) < 0)
            return -1;
    }

    /* Build the initial Linux process stack. */
    u8 *buf = kzalloc(32768);
    if (!buf) { kprintf("[linux] stack buffer alloc\n"); return -1; }
    u8 *top = buf + 32768;
    u8 *sp = top;

    sp -= 16;
    for (int i = 0; i < 16; i++) sp[i] = (u8)(0x5A + i * 7);
    u64 at_random_user = user_ptr(top, stack_top, sp);

    u32 plen = (u32)strlen(path);
    sp -= plen + 1;
    memcpy(sp, path, plen + 1);
    u64 argv0_user = user_ptr(top, stack_top, sp);

    const char *envs[] = { "HOME=/", "PATH=/bin:/usr/bin", "TERM=xinm", 0 };
    u64 envp[4]; int en = 0;
    for (int i = 0; envs[i]; i++) {
        u32 l = (u32)strlen(envs[i]);
        sp -= l + 1;
        memcpy(sp, envs[i], l + 1);
        envp[en++] = user_ptr(top, stack_top, sp);
    }

    u64 av[32]; int an = 0;
    #define AUX(k, v) do { av[an++] = (k); av[an++] = (v); } while (0)
    AUX(LINUX_AT_PHDR, bias + eh->e_phoff);
    AUX(LINUX_AT_PHENT, eh->e_phentsize);
    AUX(LINUX_AT_PHNUM, eh->e_phnum);
    AUX(LINUX_AT_PAGESZ, 4096);
    AUX(LINUX_AT_BASE, 0);
    AUX(LINUX_AT_FLAGS, 0);
    AUX(LINUX_AT_ENTRY, eh->e_entry);
    AUX(LINUX_AT_UID, 0);
    AUX(LINUX_AT_EUID, 0);
    AUX(LINUX_AT_GID, 0);
    AUX(LINUX_AT_EGID, 0);
    AUX(LINUX_AT_HWCAP, 0);
    AUX(LINUX_AT_CLKTCK, 100);
    AUX(LINUX_AT_RANDOM, at_random_user);
    AUX(LINUX_AT_NULL, 0);
    #undef AUX
    sp = (u8 *)((u64)(uintptr_t)sp & ~15ULL);
    for (int i = an - 2; i >= 0; i -= 2) {
        sp -= 16;
        *(u64 *)(void *)sp = av[i];
        *(u64 *)(void *)(sp + 8) = av[i + 1];
    }
    sp -= 8; *(u64 *)(void *)sp = 0;             /* envp terminator */
    for (int i = en - 1; i >= 0; i--) { sp -= 8; *(u64 *)(void *)sp = envp[i]; }
    sp -= 8; *(u64 *)(void *)sp = 0;             /* argv terminator */
    sp -= 8; *(u64 *)(void *)sp = argv0_user;
    sp -= 8; *(u64 *)(void *)sp = 1;             /* argc */

    u64 used = (u64)(top - sp);
    u64 user_sp = stack_top - used;
    if (copy_to_user_page(cr3, user_sp, sp, used) != 0) { kprintf("[linux] stack copy failed sp=%llx used=%llu\n", (unsigned long long)user_sp, (unsigned long long)used); kfree(buf); return -1; }
    kfree(buf);

    struct task *t = task_create_user("linux", cr3, eh->e_entry, user_sp, 4);
    if (!t) { kprintf("[linux] task create failed\n"); return -1; }
    t->user_stack = user_sp;
    t->brk_start = max_end;
    t->brk_end = max_end;
    t->heap_top = max_end;
    if (out) *out = t;
    return 0;
}

/* Linux syscall numbers (x86_64) */
#define L_READ 0
#define L_WRITE 1
#define L_OPEN 2
#define L_CLOSE 3
#define L_LSEEK 8
#define L_MMAP 9
#define L_MPROTECT 10
#define L_MUNMAP 11
#define L_BRK 12
#define L_IOCTL 16
#define L_ACCESS 21
#define L_SCHED_YIELD 24
#define L_GETPID 39
#define L_CLONE 56
#define L_EXIT 60
#define L_UNAME 63
#define L_FCNTL 72
#define L_GETCWD 79
#define L_CHDIR 80
#define L_UNLINK 87
#define L_READLINK 89
#define L_GETTIMEOFDAY 96
#define L_GETUID 102
#define L_GETGID 104
#define L_GETEUID 107
#define L_GETEGID 108
#define L_ARCH_PRCTL 158
#define L_GETTID 186
#define L_FUTEX 202
#define L_SET_TID_ADDRESS 218
#define L_CLOCK_GETTIME 228
#define L_EXIT_GROUP 231
#define L_OPENAT 257
#define L_NEWFSTATAT 262
#define L_SET_ROBUST_LIST 273
#define L_PRLIMIT64 302
#define L_GETRANDOM 318
#define L_RSEQ 334
#define L_MMAP2 192

struct linux_utsname { char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65]; };
struct linux_timespec { long tv_sec; long tv_nsec; };
struct linux_timeval { long tv_sec; long tv_usec; };

static long l_uname(u64 p)
{
    if (!p) return -1;
    struct linux_utsname *u = (struct linux_utsname *)p;
    memset(u, 0, sizeof(*u));
    strcpy(u->sysname, "Linux");
    strcpy(u->nodename, "xinm");
    strcpy(u->release, "5.15.0-xinm");
    strcpy(u->version, "XinM Linux personality");
    strcpy(u->machine, "x86_64");
    strcpy(u->domainname, "(none)");
    return 0;
}

static long l_getrandom(u64 buf, u64 len, u64 flags)
{
    (void)flags;
    if (!buf) return -1;
    u8 *p = (u8 *)buf;
    for (u64 i = 0; i < len; i++) p[i] = (u8)(i * 37 + 11);
    return (long)len;
}

static long l_clock_gettime(int clk, u64 tp)
{
    if (!tp) return -1;
    struct linux_timespec *ts = (struct linux_timespec *)tp;
    u64 ms = timer_ms();
    ts->tv_sec = (long)(ms / 1000);
    ts->tv_nsec = (long)((ms % 1000) * 1000000);
    (void)clk;
    return 0;
}

long linux_syscall_dispatch(void *regs_ptr)
{
    struct x86_regs *r = (struct x86_regs *)regs_ptr;
    u64 num = r->rax;
    long ret;
    switch (num) {
    case L_READ: ret = sys_read((int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
    case L_WRITE: ret = sys_write((int)r->rdi, (void *)r->rsi, (size_t)r->rdx); break;
    case L_OPEN: ret = sys_open((const char *)r->rdi, (int)r->rsi); break;
    case L_OPENAT: ret = sys_open((const char *)r->rsi, (int)r->rdx); break;
    case L_CLOSE: ret = sys_close((int)r->rdi); break;
    case L_LSEEK: ret = sys_lseek((int)r->rdi, r->rsi, (int)r->rdx); break;
    case L_BRK: ret = sys_brk(r->rdi); break;
    case L_MMAP: case L_MMAP2: ret = sys_mmap(r->rdi, r->rsi, r->rdx); break;
    case L_MPROTECT: case L_MUNMAP: ret = 0; break;
    case L_IOCTL: ret = 0; break;
    case L_ACCESS: ret = 0; break;
    case L_SCHED_YIELD: task_yield(); ret = 0; break;
    case L_GETPID: case L_GETTID: ret = (long)current->pid; break;
    case L_GETUID: case L_GETEUID: case L_GETGID: case L_GETEGID: ret = 0; break;
    case L_EXIT: case L_EXIT_GROUP: task_exit((int)r->rdi); break;
    case L_UNAME: ret = l_uname(r->rdi); break;
    case L_FCNTL: ret = 0; break;
    case L_GETCWD: {
        char *p = (char *)r->rdi;
        if (!p || r->rsi < 2) { ret = -1; break; }
        strcpy(p, "/"); ret = 1; break;
    }
    case L_CHDIR: ret = 0; break;
    case L_UNLINK: ret = sys_unlink((const char *)r->rdi); break;
    case L_READLINK: ret = -1; break;
    case L_GETTIMEOFDAY: {
        struct linux_timeval *tv = (struct linux_timeval *)r->rdi;
        if (tv) { u64 ms = timer_ms(); tv->tv_sec = (long)(ms/1000); tv->tv_usec = (long)((ms%1000)*1000); }
        ret = 0; break;
    }
    case L_ARCH_PRCTL:
        if (r->rdi == 0x1001) current->fs_base = r->rsi;
        ret = 0; break;
    case L_FUTEX: ret = 0; break;
    case L_SET_TID_ADDRESS: case L_SET_ROBUST_LIST: ret = (long)current->pid; break;
    case L_CLOCK_GETTIME: ret = l_clock_gettime((int)r->rdi, r->rsi); break;
    case L_PRLIMIT64: ret = 0; break;
    case L_GETRANDOM: ret = l_getrandom(r->rdi, r->rsi, r->rdx); break;
    case L_RSEQ: ret = 0; break;
    case L_CLONE: ret = -1; break;
    default:
        kprintf("[linux] unimplemented syscall %llu\n", (unsigned long long)num);
        ret = -38; /* ENOSYS */
        break;
    }
    r->rax = (u64)ret;
    return ret;
}
#else
int linux_load_elf(const void *image, size_t size, const char *path, struct task **out)
{ (void)image; (void)size; (void)path; (void)out; return -1; }
long linux_syscall_dispatch(void *regs_ptr) { (void)regs_ptr; return -38; }
#endif
