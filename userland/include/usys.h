/*
 * XinM userland syscall ABI wrappers (x86_64)
 */
#ifndef XINM_USYS_H
#define XINM_USYS_H

typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef long ssize_t;
typedef unsigned long size_t;

#define SYS_EXIT    0
#define SYS_WRITE   1
#define SYS_READ    2
#define SYS_OPEN    3
#define SYS_CLOSE   4
#define SYS_GETPID  5
#define SYS_YIELD   6
#define SYS_SLEEP   7
#define SYS_BRK     8
#define SYS_UNAME   10
#define SYS_IOCTL   11
#define SYS_REBOOT  12
#define SYS_GETTIME 13
#define SYS_FB_INFO 14
#define SYS_READDIR 18
#define SYS_SYSINFO 19
#define SYS_MKDIR   20
#define SYS_UNLINK  21
#define SYS_STAT    22
#define SYS_PS      23
#define SYS_LSPCI   24
#define SYS_MOUNTINFO 25
#define SYS_CLEAR   26
#define SYS_LINUX_SPAWN 27
#define SYS_WIN_SPAWN 28
#define SYS_X64TEST 30
#define SYS_NETINFO 31
#define SYS_MMAP    9
#define SYS_BRK     8
#define SYS_REBOOT  12
#define SYS_GETTIME 13

struct xinm_utsname {
    char sysname[16], nodename[16], release[16], version[16], machine[16];
};

struct xinm_fb_info {
    u64 phys, virt;
    u32 width, height, pitch, bpp, format;
};

struct xinm_dirent {
    char name[64];
    u64 size;
    u32 type;
    u32 reserved;
};

struct xinm_sysinfo {
    u64 mem_total_kb;
    u64 mem_free_kb;
    u64 uptime_ms;
    u64 tasks;
    u32 arch;
    u32 cpus;
};

struct xinm_stat {
    char name[64];
    u64 size;
    u32 type;
    u32 mode;
    u32 ino;
    u32 nlink;
};

struct xinm_task_info {
    u64 pid;
    u64 parent_pid;
    u64 wake_tick;
    char name[32];
    u32 state;
    u32 priority;
    u32 is_user;
    u32 reserved;
};

struct xinm_netinfo {
    unsigned char mac[6];
    unsigned char ready;
    unsigned char dhcp;
    unsigned int ip;
    unsigned int mask;
    unsigned int gateway;
    unsigned int dns;
    unsigned long long rx_packets;
    unsigned long long tx_packets;
    unsigned long long rx_bytes;
    unsigned long long tx_bytes;
    unsigned long long drop;
};

struct xinm_pci_info {
    u16 vendor;
    u16 device;
    u8 bus;
    u8 slot;
    u8 func;
    u8 class_code;
    u8 subclass;
    u8 prog_if;
    u8 revision;
    u8 irq;
    u8 reserved[7];
};

struct xinm_mount_info {
    char path[64];
    u32 index;
    u32 reserved;
};

#define XINM_O_CREAT 0x40
#define XINM_O_TRUNC 0x200

static inline long sys_call3(long n, long a, long b, long c)
{
    long ret;
#if defined(__aarch64__)
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    __asm__ volatile ("svc #0" : "+r"(x0)
                      : "r"(x8), "r"(x1), "r"(x2) : "memory");
    ret = x0;
#elif defined(__i386__)
    __asm__ volatile ("int $0x80" : "=a"(ret)
                      : "a"(n), "b"(a), "c"(b), "d"(c)
                      : "memory");
#else
    __asm__ volatile ("int $0x80" : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b), "d"(c)
                      : "memory");
#endif
    return ret;
}

static inline long sys_call1(long n, long a)
{
    return sys_call3(n, a, 0, 0);
}

static inline long sys_write(int fd, const void *buf, size_t len)
{
    return sys_call3(SYS_WRITE, fd, (long)buf, (long)len);
}

static inline long sys_read(int fd, void *buf, size_t len)
{
    return sys_call3(SYS_READ, fd, (long)buf, (long)len);
}

static inline int sys_open(const char *path, int flags)
{
    return (int)sys_call3(SYS_OPEN, (long)path, flags, 0);
}

static inline int sys_close(int fd) { return (int)sys_call1(SYS_CLOSE, fd); }
static inline long sys_getpid(void) { return sys_call1(SYS_GETPID, 0); }
static inline long sys_sleep_ms(long ms) { return sys_call1(SYS_SLEEP, ms); }
static inline long sys_yield(void) { return sys_call1(SYS_YIELD, 0); }
static inline long sys_uname(struct xinm_utsname *u) { return sys_call1(SYS_UNAME, (long)u); }
static inline long sys_fb_info(struct xinm_fb_info *i) { return sys_call1(SYS_FB_INFO, (long)i); }
static inline long sys_readdir(const char *p, long i, struct xinm_dirent *d)
{
    return sys_call3(SYS_READDIR, (long)p, i, (long)d);
}
static inline long sys_sysinfo(struct xinm_sysinfo *s) { return sys_call1(SYS_SYSINFO, (long)s); }
static inline long sys_netinfo(struct xinm_netinfo *n) { return sys_call1(SYS_NETINFO, (long)n); }
static inline long sys_mkdir(const char *p) { return sys_call1(SYS_MKDIR, (long)p); }
static inline long sys_unlink(const char *p) { return sys_call1(SYS_UNLINK, (long)p); }
static inline long sys_stat(const char *p, struct xinm_stat *s) { return sys_call3(SYS_STAT, (long)p, (long)s, 0); }
static inline long sys_ps(struct xinm_task_info *b, long n) { return sys_call3(SYS_PS, (long)b, n, 0); }
static inline long sys_lspci(struct xinm_pci_info *b, long n) { return sys_call3(SYS_LSPCI, (long)b, n, 0); }
static inline long sys_mountinfo(struct xinm_mount_info *b, long n) { return sys_call3(SYS_MOUNTINFO, (long)b, n, 0); }
static inline long sys_clear(void) { return sys_call1(SYS_CLEAR, 0); }
static inline long sys_lseek(int fd, long off, int whence) { return sys_call3(260, fd, off, whence); }
static inline long sys_mmap(long addr, long len, long prot) { return sys_call3(SYS_MMAP, addr, len, prot); }
static inline long sys_brk(long addr) { return sys_call1(SYS_BRK, addr); }
static inline long sys_reboot(int mode) { return sys_call1(SYS_REBOOT, mode); }
static inline long sys_gettime(void) { return sys_call1(SYS_GETTIME, 0); }
static inline long sys_exit(int code)
{
    return sys_call1(SYS_EXIT, code);
}

#endif
