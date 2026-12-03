/*
 * XinM_Kernel - dual-stack syscall ABI (XinM native + POSIX-compatible)
 */
#ifndef XINM_SYSCALL_H
#define XINM_SYSCALL_H

#include "types.h"

/* XinM native syscalls (0..127) */
#define SYS_EXIT        0
#define SYS_WRITE       1
#define SYS_READ        2
#define SYS_OPEN        3
#define SYS_CLOSE       4
#define SYS_GETPID      5
#define SYS_YIELD       6
#define SYS_SLEEP       7
#define SYS_BRK         8
#define SYS_MMAP        9
#define SYS_UNAME       10
#define SYS_IOCTL       11
#define SYS_REBOOT      12
#define SYS_GETTIME     13
#define SYS_FB_INFO     14
#define SYS_INPUT_READ  15
#define SYS_SPAWN       16
#define SYS_WAITPID     17
#define SYS_READDIR     18
#define SYS_SYSINFO     19
#define SYS_MKDIR       20
#define SYS_UNLINK      21
#define SYS_STAT        22
#define SYS_PS          23
#define SYS_LSPCI       24
#define SYS_MOUNTINFO   25
#define SYS_CLEAR       26
#define SYS_LINUX_SPAWN 27
#define SYS_WIN_SPAWN   28
#define SYS_X64TEST     30
#define SYS_NETINFO     31

/* POSIX-compatible syscalls (256..511) */
#define PSYS_READ       256
#define PSYS_WRITE      257
#define PSYS_OPEN       258
#define PSYS_CLOSE      259
#define PSYS_LSEEK      260
#define PSYS_GETPID     261
#define PSYS_SLEEP      262
#define PSYS_EXIT       263
#define PSYS_BRK        264
#define PSYS_MMAP       265
#define PSYS_UNAME      266
#define PSYS_IOCTL      267
#define PSYS_FORK       268
#define PSYS_EXECVE     269
#define PSYS_WAITPID    270
#define PSYS_GETTIMEOFDAY 271
#define PSYS_NANOSLEEP  272

struct xinm_utsname {
    char sysname[16];
    char nodename[16];
    char release[16];
    char version[16];
    char machine[16];
};

struct xinm_fb_info {
    u64 phys;
    u64 virt;
    u32 width;
    u32 height;
    u32 pitch;
    u32 bpp;
    u32 format;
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

struct xinm_netinfo {
    u8  mac[6];
    u8  ready;
    u8  dhcp;
    u32 ip;
    u32 mask;
    u32 gateway;
    u32 dns;
    u64 rx_packets;
    u64 tx_packets;
    u64 rx_bytes;
    u64 tx_bytes;
    u64 drop;
};

struct xinm_mount_info {
    char path[64];
    u32 index;
    u32 reserved;
};

#define XINM_AT_FDCWD (-100)
#define XINM_O_RDONLY 0
#define XINM_O_WRONLY 1
#define XINM_O_RDWR   2
#define XINM_O_CREAT  0x40
#define XINM_O_TRUNC  0x200

void syscall_init(void);
#if defined(__x86_64__)
void syscall_set_kstack(u64 top);
#endif
void syscall_dispatch(void *regs);

#endif
