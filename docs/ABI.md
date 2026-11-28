# XinM_OS ABI（0.2）

## 原生 syscall（向量 0x80）

寄存器约定：x86_64 `rax` 号、`rdi/rsi/rdx` 参数；i686 `eax` 号、栈参数；ARM64 使用 `x8` 号与 `x0..x2` 参数（以各架构入口为准）。

| 号 | 名称 | 说明 |
|---|---|---|
| 0 | SYS_EXIT | 退出当前任务 |
| 1 | SYS_WRITE | 写 fd |
| 2 | SYS_READ | 读 fd |
| 3 | SYS_OPEN | 打开路径 |
| 4 | SYS_CLOSE | 关闭 fd |
| 5 | SYS_LSEEK | 定位 |
| 6 | SYS_STAT | 路径 stat |
| 7 | SYS_READDIR | 目录项 |
| 8 | SYS_UNAME | uname |
| 9 | SYS_GETPID | pid |
| 10 | SYS_SLEEP | 睡眠 |
| 11 | SYS_YIELD | 让出 |
| 12 | SYS_MMAP | 匿名映射 |
| 13 | SYS_BRK | 堆顶 |
| 14 | SYS_SPAWN | 原生程序 |
| 15 | SYS_GETCWD | 当前目录 |
| 16 | SYS_CHDIR | 切换目录 |
| 17 | SYS_MKDIR | 创建目录 |
| 18 | SYS_UNLINK | 删除 |
| 19 | SYS_SYSINFO | 内存信息 |
| 20 | SYS_LSPCI | PCI 列表 |
| 21 | SYS_CLEAR | 清屏 |
| 22 | SYS_REBOOT | 重启 |
| 23 | SYS_PS | 进程列表 |
| 24 | SYS_EXEC | 保留 |
| 25 | SYS_MOUNTINFO | 挂载点 |
| 26 | SYS_GETTID | tid |
| 27 | SYS_LINUX_SPAWN | 运行 Linux ELF |
| 28 | SYS_WIN_SPAWN | 运行 PE |
| 29 | SYS_COMPAT_INFO | 兼容层信息 |
| 30 | SYS_X64TEST | 用 x64emu 解释 ELF |

## Linux syscall（向量 0x81）

按 x86_64 Linux 约定：`rax` 号、`rdi/rsi/rdx/r10/r8/r9` 参数；返回值负数表示 `-errno`。已实现：

`read(0) write(1) open(2) close(3) stat(4) fstat(5) lstat(6) poll(7) lseek(8) mmap(9) mprotect(10) munmap(11) brk(12) rt_sigaction(13) rt_sigprocmask(14) ioctl(16) access(21) sched_yield(24) mremap(25) msync(26) getpid(39) getuid(102) getgid(104) geteuid(107) getegid(108) uname(63) fcntl(72) getcwd(79) chdir(80) unlink(87) gettimeofday(96) arch_prctl(158) futex(202) set_tid_address(218) clock_gettime(228) exit_group(231) exit(60) set_robust_list(273) prlimit64(302) getrandom(318) rseq(334) openat(257)`

`clone` 当前返回失败；不支持动态链接器/PIE。

## Win32 导入（向量 0x82）

stub：`mov eax,id; int 0x82; ret`。已实现：

`GetStdHandle`、`WriteFile`、`ReadFile`、`ExitProcess`、`GetLastError`、`Sleep`、`GetTickCount`、`GetTickCount64`、`VirtualAlloc`、`VirtualFree`、`LoadLibraryA`、`LoadLibraryW`、`GetProcAddress`、`GetCommandLineA`、`GetCommandLineW`。后三个当前返回 0。

## x64emu

不是 Linux ABI 的替代品：只解释 ELF PT_LOAD 与 1 MiB 模拟栈；模拟 `write/exit/getpid`；未实现 opcode 立即终止。仅用于验证“32 位 CPU 跑部分 64 位程序”的路径。
