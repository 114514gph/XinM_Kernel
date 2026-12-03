/*
 * XinM_Kernel - syscall entry and native/POSIX dispatch
 */
#include "syscall.h"
#include "x86_setup.h"
#include "sched.h"
#include "console.h"
#include "timer.h"
#include "string.h"
#include "kprintf.h"
#include "arch.h"
#include "boot.h"
#include "vfs.h"
#include "mm.h"
#include "pci.h"
#if defined(__x86_64__)
#include "net.h"
#endif
#include "io.h"
#include "linux.h"
#include "win32.h"
#include "x64emu.h"
#if defined(__aarch64__)
#include "arm64.h"
#endif

#define EINVAL 22
#define ENOSYS 38
#define EAGAIN 11
#define ENOMEM 12

long sys_write(int fd, const void *buf, size_t len)
{
    if (!buf) return -EINVAL;
    if (fd == 1 || fd == 2) {
        char tmp[512];
        size_t left = len;
        const char *p = (const char *)buf;
        while (left) {
            size_t chunk = left > sizeof(tmp) - 1 ? sizeof(tmp) - 1 : left;
            memcpy(tmp, p, chunk);
            tmp[chunk] = 0;
            console_write(tmp);
            p += chunk;
            left -= chunk;
        }
        return (long)len;
    }
    struct file *f = vfs_fd_get(fd);
    if (!f) return -EINVAL;
    return vfs_write(f, buf, len);
}

long sys_read(int fd, void *buf, size_t len)
{
    if (!buf || !len) return -EINVAL;
    if (fd != 0) {
        struct file *f = vfs_fd_get(fd);
        if (!f) return -EINVAL;
        return vfs_read(f, buf, len);
    }
    char *p = (char *)buf;
    size_t got = 0;
    while (got < len) {
        int c = console_poll_char();
        if (c < 0) {
            if (got) break;
            task_sleep_ms(10);
            continue;
        }
        p[got++] = (char)c;
        if (c == '\n') break;
    }
    return (long)got;
}

long sys_open(const char *path, int flags)
{
    if (!path) return -EINVAL;
    struct file *f = vfs_open_path(path, flags);
    if (!f) return -2;
    int fd = vfs_fd_alloc(f);
    if (fd < 0) { vfs_file_put(f); return -24; }
    return fd;
}

long sys_close(int fd)
{
    return vfs_fd_close(fd);
}

struct xinm_sysinfo {
    u64 mem_total_kb, mem_free_kb, uptime_ms, tasks;
    u32 arch, cpus;
};

struct xinm_dirent {
    char name[64];
    u64 size;
    u32 type;
    u32 reserved;
};

long sys_readdir(const char *path, u32 index, struct xinm_dirent *out)
{
    if (!path || !out) return -EINVAL;
    struct vfs_node *n = vfs_lookup_path(path);
    if (!n) return -2;
    memset(out, 0, sizeof(*out));
    if (vfs_readdir(n, index, out->name, &out->size, (u8 *)&out->type) < 0)
        return -1;
    return 0;
}

long sys_brk(u64 requested)
{
    if (!current || !current->cr3) return -1;
    u64 base = current->brk_start ? current->brk_start : current->heap_top;
    u64 old = current->brk_end ? current->brk_end : base;
    u64 newbrk = ALIGN_UP(requested, PAGE_SIZE_);
    if (newbrk < base) return (long)old;
    if (newbrk > old) {
        for (u64 va = old; va < newbrk; va += PAGE_SIZE_) {
            u64 phys = pmm_alloc_pages_zeroed(1);
            if (!phys) return (long)old;
            if (vmm_map_page(current->cr3, va, phys,
                             PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX) < 0)
                return (long)old;
        }
    }
    current->brk_end = newbrk;
    current->heap_top = newbrk;
    return (long)newbrk;
}

long sys_mmap(u64 addr, u64 len, u64 prot)
{
    (void)prot;
    if (!current || !current->cr3 || !len) return -EINVAL;
    len = ALIGN_UP(len, PAGE_SIZE_);
    u64 base = addr ? ALIGN_DOWN(addr, PAGE_SIZE_) : ALIGN_UP(current->heap_top, PAGE_SIZE_);
    if (!base) base = ALIGN_UP(current->brk_start, PAGE_SIZE_);
    if (base + len >= USER_LIMIT) return -ENOMEM;
    for (u64 va = base; va < base + len; va += PAGE_SIZE_) {
        u64 phys = pmm_alloc_pages_zeroed(1);
        if (!phys) return -ENOMEM;
        if (vmm_map_page(current->cr3, va, phys,
                         PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX) < 0)
            return -ENOMEM;
    }
    if (base + len > current->heap_top) current->heap_top = base + len;
    return (long)base;
}

static long sys_mkdir(const char *path)
{
    if (!path || !*path) return -EINVAL;
    return vfs_mkdir_path(path) ? 0 : -1;
}

long sys_unlink(const char *path)
{
    if (!path || !*path) return -EINVAL;
    return vfs_unlink_path(path);
}

static long sys_stat(const char *path, struct xinm_stat *out)
{
    if (!path || !out) return -EINVAL;
    struct vfs_stat_info st;
    if (vfs_stat_path(path, &st) < 0) return -2;
    memset(out, 0, sizeof(*out));
    strncpy(out->name, st.name, sizeof(out->name) - 1);
    out->size = st.size;
    out->type = st.type;
    out->mode = st.mode;
    out->ino = st.ino;
    out->nlink = st.nlink;
    return 0;
}

static long sys_ps(struct xinm_task_info *buf, u32 max)
{
    if (!buf || !max) return -EINVAL;
    u32 n = 0;
    for (struct task *t = task_at(0); t && n < max; t = t->next_all) {
        memset(&buf[n], 0, sizeof(buf[n]));
        buf[n].pid = t->pid;
        buf[n].parent_pid = t->parent ? t->parent->pid : 0;
        buf[n].wake_tick = t->wake_tick;
        strncpy(buf[n].name, t->name, sizeof(buf[n].name) - 1);
        buf[n].state = t->state;
        buf[n].priority = t->priority;
        buf[n].is_user = t->is_user;
        n++;
    }
    return (long)n;
}

static long sys_lspci(struct xinm_pci_info *buf, u32 max)
{
    if (!buf || !max) return -EINVAL;
    u32 count = pci_device_count();
    if (count > max) count = max;
    for (u32 i = 0; i < count; i++) {
        struct pci_device *d = pci_device_at(i);
        memset(&buf[i], 0, sizeof(buf[i]));
        buf[i].bus = d->bus; buf[i].slot = d->slot; buf[i].func = d->func;
        buf[i].vendor = d->vendor; buf[i].device = d->device;
        buf[i].class_code = d->class_code; buf[i].subclass = d->subclass;
        buf[i].prog_if = d->prog_if; buf[i].revision = d->revision;
        buf[i].irq = d->irq;
    }
    return (long)count;
}

static long sys_mountinfo(struct xinm_mount_info *buf, u32 max)
{
    if (!buf || !max) return -EINVAL;
    u32 count = vfs_mount_count();
    if (count > max) count = max;
    for (u32 i = 0; i < count; i++) {
        struct vfs_mount_info mi;
        if (vfs_mount_at(i, &mi) < 0) return -1;
        memset(&buf[i], 0, sizeof(buf[i]));
        strncpy(buf[i].path, mi.path, sizeof(buf[i].path) - 1);
        buf[i].index = mi.index;
    }
    return (long)count;
}

long sys_lseek(int fd, u64 off, int whence)
{
    struct file *f = vfs_fd_get(fd);
    if (!f) return -EINVAL;
    u64 pos;
    if (whence == 0) pos = off;
    else if (whence == 1) pos = f->offset + off;
    else if (whence == 2) pos = f->node->size + off;
    else return -EINVAL;
    f->offset = pos;
    return (long)pos;
}

static long sys_uname(struct xinm_utsname *u)
{
    if (!u) return -EINVAL;
    memset(u, 0, sizeof(*u));
    strcpy(u->sysname, "XinM_OS");
    strcpy(u->nodename, "xinm");
    strcpy(u->release, VERSION_STRING);
    strcpy(u->version, CODENAME_STRING " kernel");
    strcpy(u->machine, XINM_ARCH_STR);
    return 0;
}

static long sys_fb_info(struct xinm_fb_info *info)
{
    if (!info) return -EINVAL;
    memset(info, 0, sizeof(*info));
    info->phys = g_boot_info->fb_phys;
    info->virt = g_boot_info->fb_virt;
    info->width = console_fb_width();
    info->height = console_fb_height();
    info->pitch = console_fb_pitch();
    info->bpp = 32;
    info->format = g_boot_info->fb_format;
    return 0;
}

static long sys_linux_spawn(const char *path)
{
    if (!path || !*path) return -EINVAL;
    struct file *f = vfs_open_path(path, 0);
    if (!f) return -2;
    u64 sz = f->node->size;
    if (sz == 0 || sz > 64 * 1024 * 1024) { vfs_file_put(f); return -EINVAL; }
    void *img = kmalloc((size_t)sz);
    if (!img) { vfs_file_put(f); return -ENOMEM; }
    ssize_t got = vfs_read(f, img, (size_t)sz);
    vfs_file_put(f);
    if (got <= 0) { kfree(img); return -1; }
    struct task *t = NULL;
    int r = linux_load_elf(img, (size_t)got, path, &t);
    kfree(img);
    if (r != 0 || !t) return -1;
    return (long)t->pid;
}

static long sys_win_spawn(const char *path)
{
    if (!path || !*path) return -EINVAL;
    struct file *f = vfs_open_path(path, 0);
    if (!f) return -2;
    u64 sz = f->node->size;
    if (sz == 0 || sz > 64 * 1024 * 1024) { vfs_file_put(f); return -EINVAL; }
    void *img = kmalloc((size_t)sz);
    if (!img) { vfs_file_put(f); return -ENOMEM; }
    ssize_t got = vfs_read(f, img, (size_t)sz);
    vfs_file_put(f);
    if (got <= 0) { kfree(img); return -1; }
    struct task *t = NULL;
    int r = win32_load_pe(img, (size_t)got, path, &t);
    kfree(img);
    if (r != 0 || !t) return -1;
    return (long)t->pid;
}

static long sys_x64test(const char *path)
{
#if defined(__x86_64__) || defined(__i386__)
    if (!path || !*path) return -EINVAL;
    struct file *f = vfs_open_path(path, 0);
    if (!f) return -2;
    u64 sz = f->node->size;
    if (sz == 0 || sz > 32 * 1024 * 1024) { vfs_file_put(f); return -EINVAL; }
    void *img = kmalloc((size_t)sz);
    if (!img) { vfs_file_put(f); return -ENOMEM; }
    ssize_t got = vfs_read(f, img, (size_t)sz);
    vfs_file_put(f);
    if (got <= 0) { kfree(img); return -1; }
    int code = 0;
    int r = x64emu_run_elf(img, (size_t)got, &code);
    kfree(img);
    if (r != 0) return -1;
    return code;
#else
    (void)path;
    return -ENOSYS;
#endif
}

static long do_native(u64 num, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    switch (num) {
    case SYS_EXIT:
        task_exit((int)a);
    case SYS_WRITE:
        return sys_write((int)a, (void *)b, (size_t)c);
    case SYS_READ:
        return sys_read((int)a, (void *)b, (size_t)c);
    case SYS_OPEN:
        return sys_open((const char *)a, (int)b);
    case SYS_CLOSE:
        return sys_close((int)a);
    case SYS_GETPID:
        return (long)current->pid;
    case SYS_YIELD:
        task_yield();
        return 0;
    case SYS_SLEEP:
        task_sleep_ms(a);
        return 0;
    case SYS_UNAME:
        return sys_uname((struct xinm_utsname *)a);
    case SYS_GETTIME:
        return (long)timer_ms();
    case SYS_FB_INFO:
        return sys_fb_info((struct xinm_fb_info *)a);
    case 18: /* SYS_READDIR */
        return sys_readdir((const char *)a, (u32)b, (struct xinm_dirent *)c);
    case SYS_INPUT_READ: {
        int ch = console_poll_char();
        return ch < 0 ? -EAGAIN : ch;
    }
    case SYS_BRK:
        return sys_brk(a);
    case SYS_MMAP:
        return sys_mmap(a, b, c);
    case SYS_MKDIR:
        return sys_mkdir((const char *)a);
    case SYS_UNLINK:
        return sys_unlink((const char *)a);
    case SYS_STAT:
        return sys_stat((const char *)a, (struct xinm_stat *)b);
    case SYS_PS:
        return sys_ps((struct xinm_task_info *)a, (u32)b);
    case SYS_LSPCI:
        return sys_lspci((struct xinm_pci_info *)a, (u32)b);
    case SYS_MOUNTINFO:
        return sys_mountinfo((struct xinm_mount_info *)a, (u32)b);
    case SYS_CLEAR:
        console_clear();
        return 0;
    case SYS_LINUX_SPAWN:
        return sys_linux_spawn((const char *)a);
    case SYS_WIN_SPAWN:
        return sys_win_spawn((const char *)a);
    case SYS_X64TEST:
        return sys_x64test((const char *)a);
    case SYS_NETINFO: {
#if defined(__x86_64__)
        struct xinm_netinfo *ni = (struct xinm_netinfo *)a;
        if (!ni) return -EINVAL;
        const struct net_config *c = net_get_config();
        const struct net_stats *st = net_get_stats();
        memset(ni, 0, sizeof(*ni));
        memcpy(ni->mac, c->mac, 6);
        ni->ready = (u8)(net_ready() ? 1 : 0);
        ni->dhcp = c->dhcp;
        ni->ip = c->ip;
        ni->mask = c->mask;
        ni->gateway = c->gateway;
        ni->dns = c->dns;
        ni->rx_packets = st->rx_packets;
        ni->tx_packets = st->tx_packets;
        ni->rx_bytes = st->rx_bytes;
        ni->tx_bytes = st->tx_bytes;
        ni->drop = st->drop;
        return 0;
#else
        (void)a; return -ENOSYS;
#endif
    }
    case SYS_REBOOT: {
#if defined(__aarch64__)
        register u64 x0 __asm__("x0") = 0x84000009ULL; /* PSCI SYSTEM_RESET */
        __asm__ volatile ("hvc #0" : : "r"(x0) : "memory");
#else
        outb(0x64, 0xFE);
        for (;;) __asm__ volatile ("cli; hlt");
#endif
        return 0;
    }
    case SYS_SYSINFO: {
        struct xinm_sysinfo *si = (struct xinm_sysinfo *)a;
        if (!si) return -EINVAL;
        u64 total = 0, free_pages = 0, used = 0;
        pmm_stats(&total, &free_pages, &used);
        memset(si, 0, sizeof(*si));
        si->mem_total_kb = total * 4;
        si->mem_free_kb = free_pages * 4;
        si->uptime_ms = timer_ms();
        si->tasks = task_count();
        si->arch = XINM_ARCH_ID;
        si->cpus = 1;
        return 0;
    }
    default:
        (void)b; (void)c; (void)d; (void)e;
        return -ENOSYS;
    }
}

static long do_posix(u64 num, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    switch (num) {
    case PSYS_WRITE: return sys_write((int)a, (void *)b, (size_t)c);
    case PSYS_READ:  return sys_read((int)a, (void *)b, (size_t)c);
    case PSYS_OPEN:  return sys_open((const char *)a, (int)b);
    case PSYS_CLOSE: return sys_close((int)a);
    case PSYS_LSEEK: return sys_lseek((int)a, b, (int)c);
    case PSYS_BRK:   return sys_brk(a);
    case PSYS_MMAP:  return sys_mmap(a, b, c);
    case PSYS_GETPID: return (long)current->pid;
    case PSYS_SLEEP: task_sleep_ms(a * 1000); return 0;
    case PSYS_EXIT: task_exit((int)a);
    case PSYS_UNAME: return sys_uname((struct xinm_utsname *)a);
    case PSYS_NANOSLEEP: task_sleep_ms((a * 1000) / 1000000); return 0;
    default: (void)b; (void)c; (void)d; (void)e; return -ENOSYS;
    }
}

void syscall_dispatch(void *regs_ptr)
{
#if defined(__aarch64__)
    struct arm64_regs *r = (struct arm64_regs *)regs_ptr;
    u64 num = r->x[8];
    long ret;
    if (num < 128)
        ret = do_native(num, r->x[0], r->x[1], r->x[2], r->x[3], r->x[4]);
    else if (num >= 256 && num < 512)
        ret = do_posix(num, r->x[0], r->x[1], r->x[2], r->x[3], r->x[4]);
    else
        ret = -ENOSYS;
    r->x[0] = (u64)ret;
#else
    struct x86_regs *r = (struct x86_regs *)regs_ptr;
#if defined(__i386__)
    u64 num = r->eax;
    long ret;
    if (num < 128)
        ret = do_native(num, r->ebx, r->ecx, r->edx, r->esi, r->edi);
    else if (num >= 256 && num < 512)
        ret = do_posix(num, r->ebx, r->ecx, r->edx, r->esi, r->edi);
    else
        ret = -ENOSYS;
    r->eax = (u32)ret;
#else
    u64 num = r->rax;
    long ret;
    if (num < 128)
        ret = do_native(num, r->rdi, r->rsi, r->rdx, r->r10, r->r8);
    else if (num >= 256 && num < 512)
        ret = do_posix(num, r->rdi, r->rsi, r->rdx, r->r10, r->r8);
    else
        ret = -ENOSYS;
    r->rax = (u64)ret;
#endif
#endif
}

#if defined(__x86_64__)
u64 g_syscall_kstack;
volatile u64 syscall_user_rsp;
extern void syscall_entry(void);

static inline u64 rdmsr64(u32 msr)
{
    u32 lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
static inline void wrmsr64(u32 msr, u64 v)
{
    __asm__ volatile ("wrmsr" :: "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

void syscall_set_kstack(u64 top) { g_syscall_kstack = top; }
void syscall_init(void)
{
    u64 efer = rdmsr64(0xC0000080);
    wrmsr64(0xC0000080, efer | 1ULL);                 /* SCE */
    wrmsr64(0xC0000081, ((0x23ULL - 16) << 48) | (0x08ULL << 32));
    wrmsr64(0xC0000082, (u64)(uintptr_t)syscall_entry); /* LSTAR */
    wrmsr64(0xC0000084, 0x200ULL);                       /* clear IF */
}
#else
void syscall_init(void) {}
#endif
