# XinM_Kernel / XinM_OS

**版本：0.3.0 (Nexus)**  
**Copyright (c) 2026 MengYou Studio. All rights reserved.**

XinM_Kernel 是一个从零实现的自研内核与操作系统工程：自研 UEFI 引导器、三架构内核、ring3/EL0 用户态 init 与 Shell，不依赖 Linux/Windows 内核，也不使用 GRUB 等现成引导器。

0.3 的重点是“跨架构启动 + 图形桌面 + 文件系统写能力 + 兼容层 + 可验证的命令行”。它不是生产系统，所有兼容层都是研究性质的增量实现。

## 已实现

| 能力 | x86_64 | i686 | ARM64 | 说明 |
|---|---|---|---|---|
| 自研 UEFI 引导器 | 是 | 是 | 是 | x86_64/IA32/AA64 |
| 32 位固件提升到 x86_64 | — | 是（CPU 支持长模式时） | — | IA32 引导器检测 CPUID，加载 x64 内核 |
| 内核启动阶段日志 | 14 阶段 | 14 阶段 | 14 阶段 | `[boot 01]…[boot 14]` + 汇总 |
| FAT32 | 读写 | 读写 | 读写 | 8.3 短名，ESP 系统盘 |
| FAT12/FAT16 | 读写 | 读写 | 读写 | 12/16 位 FAT，创建/删除/扩展写 |
| exFAT | 读写 | 读写 | 读写 | 数据盘，UTF-16 名称、位图、目录项、递归删除 |
| NTFS / ReFS | 未实现 | 未实现 | 未实现 | 规格与完整语义远超本轮；当前不伪装成可用 |
| Linux x86_64 personality | 是 | 否 | 否 | 静态 ELF64、SYSCALL、基础系统调用 |
| Windows PE32+ / Win32 | 最小 | 否 | 否 | console、导入 stub、少量 kernel32 |
| x64emu（纯 32 位跑部分 64 位程序） | 可用 | 可用 | 否 | 解释器子集；未实现 SSE/AVX |
| 原生 Shell | 是 | 是 | 是 | native/bash/cmd/powershell 别名模式 |
| IPv4 网络栈 | 是 | 否 | 否 | e1000、DHCP、DNS、ICMP、最小 TCP；详见 `docs/NETWORK.md` |

### 启动与内核

- 自研 UEFI 应用：`BOOTX64.EFI`、`BOOTIA32.EFI`、`BOOTAA64.EFI`。
- x86_64：PMM/VMM、slab heap、GDT/IDT/PIC/APIC timer、抢占式优先级调度、VFS、virtio-blk、PS/2 键盘、framebuffer console。
- i686：PAE 页表、32 位内核栈与上下文切换、同样的 VFS/驱动/调度框架。
- ARM64：TTBR0/TTBR1 页表、EL0 用户态、GIC/计时器、virtio-mmio、ramfb console。
- IA32 引导器在 CPU 支持长模式时构建 x86_64 页表并进入 64 位内核；否则进入 i686 内核。
- 开机第一屏：自研 UEFI splash，1920×1080 / 1280×720 / 1024×768 三套 BGRA 资源，直接写线性 framebuffer 并绘制 8 阶段进度条；见 [docs/BOOT_SPLASH.md](docs/BOOT_SPLASH.md) 与 [QEMU 实拍](docs/screenshots/bootlogo-qemu.png)。

### 文件系统

- `fat32.c`：FAT32 读写，挂载 ESP 到 `/mnt/esp`。
- `exfat.c`：exFAT 读写，挂载数据盘到 `/mnt/data`；支持创建/删除文件与目录、扩展写、连续簇与 FAT 链读取。
- `fat12.c`：FAT12/FAT16 读写，挂载遗留/可移动 FAT 卷；支持创建、删除、扩展写与子目录。
- `fat32.c`：FAT32 读写，支持 create/unlink、8.3 短名与目录扩展。
- 系统根当前是内存 VFS/ramfs，不是 NTFS 系统盘；NTFS/ReFS 驱动尚未实现，详见限制。
- 图形桌面是独立仓库 `XinM_Desktop`，通过 `DESKTOP_DIR` 以外部组件链接进内核；不设置时构建 headless 内核。

### 图形桌面

- 独立仓库 `XinM_Desktop`：1920×1080 内核态合成器、窗口管理器、任务栏、开始菜单、文件管理器、终端、文本编辑器、设置、计算器、图片查看器、时钟、存储挂件与三主题切换。
- 默认 Carlito ASCII TTF 矢量字体；`DESKTOP_DIR=../XinM_Desktop make image` 将桌面链接进镜像，`-DXINM_DESKTOP` 控制内核走图形启动路径。
- 截图：[桌面](docs/screenshots/x86_64-desktop-0.3.png)、[开始菜单](docs/screenshots/x86_64-desktop-start-0.3.png)。

### 兼容层

- Linux：`kernel/compat/linux/linux.c` 加载 ELF64 `ET_EXEC`，构建 argc/argv/envp/auxv 初始栈，提供 read/write/open/openat/close/lseek/brk/mmap/mprotect/munmap/ioctl/access/getpid/getuid/uname/fcntl/getcwd/chdir/unlink/gettimeofday/arch_prctl/futex/clock_gettime/getrandom 等调用；`clone` 目前返回失败。
- Windows：`kernel/compat/win32/win32.c` 解析 PE32+、节表、导入表、IAT；用户态 stub 通过 `int 0x82` 进入内核；已导出 `GetStdHandle`、`WriteFile`、`ReadFile`、`ExitProcess`、`GetLastError`、`Sleep`、`GetTickCount/64`、`VirtualAlloc`、`VirtualFree`、`LoadLibraryA/W`、`GetProcAddress`、`GetCommandLineA/W`（后三者当前返回 0）。
- x64emu：`kernel/compat/x64emu/x64emu.c` 是显式解释器，不是“把 64 位指令硬塞进 32 位 CPU”。未识别 opcode 会打印 `[x64emu] unsupported opcode ...` 并终止，不静默错执行。

### 命令行

原生命令覆盖：`ls/dir/gci`、`cd`、`pwd`、`cat/type/gc`、`mkdir/md`、`touch`、`write/set-content/sc`、`append/add-content`、`rm/del`、`cp/copy`、`mv/move/ren`、`stat`、`tree`、`df/vol/mountinfo`、`ps/tasklist/get-process`、`lspci`、`free/sysinfo`、`uname/ver`、`uptime/date`、`mmap/brk`、`echo`、`wc`、`head`、`grep`、`find`、`clear/cls`、`history`、`shell`、`sleep`、`reboot`、`exit`、`whoami`、`test-path`、`linux`、`win`、`x64test`、`compat`。

`shell native|bash|cmd|powershell` 切换别名视图；cmd 与 PowerShell 的主要文件/进程命令共用同一套内核 VFS 与 syscall。

## 构建

```sh
make all          # x86_64 + i686 + ARM64 内核与三个 UEFI 引导器
make image        # 生成 x86_64 ESP 镜像（headless）
make image DESKTOP_DIR=../XinM_Desktop  # 带图形桌面的 x86_64 镜像
make image-all    # 生成三张 ESP 镜像
make data         # 生成 128 MiB exFAT 数据盘
make linux-test   # 生成静态 Linux 测试 ELF
make win-test     # 生成 PE32+ 测试程序
```

产物：

```text
build/x64/{xinm_x86_64.elf,BOOTX64.EFI,init_x86_64.elf}
build/i686/{xinm_i686.elf,BOOTIA32.EFI,init_i686.elf}
build/arm64/{xinm_arm64.elf,BOOTAA64.EFI,init_arm64.elf}
build/esp-x64.img  build/esp-ia32.img  build/esp-arm64.img
build/data.img     build/linux-hello   build/win-hello.exe
```

更完整的依赖、QEMU 命令与测试步骤见 [docs/BUILD.md](docs/BUILD.md) 和 [docs/TESTING.md](docs/TESTING.md)。

## 已知限制（0.3 必须如实说明）

1. **NTFS 与 ReFS 没有驱动**。ReFS 规格未公开，工程上不做“看似能挂载”的假实现；NTFS 系统根仍是 0.4 目标。当前系统根是 ramfs，ESP 是 FAT32，数据盘是 exFAT。
2. FAT 说明：FAT12/FAT16 已支持读写/创建/删除，FAT32 已支持 create/unlink，exFAT 目录 `rm` 为递归删除；长文件名仍只支持 8.3（FAT）与 ASCII 名称（exFAT）。
3. **Linux personality 只支持 x86_64、静态 ELF64 ET_EXEC**；不支持 PIE、动态链接器、完整 clone/线程；i686/ARM64 上 `linux` 明确报 `cannot load ELF`。
4. **Windows 只支持 PE32+ console 与最小导入层**；不支持 PE32、GUI、完整 Win32 API、msvcrt、TLS、SEH。
5. **x64emu 是 BETA 指令子集**；未实现 SSE/AVX/AVX2，遇到未知 opcode 终止；只有 i686/x86_64 构建包含它。
6. **ARM64 的交互式 Shell 输入在部分 QEMU 配置下不稳定**；启动、demo、文件列表已实测，命令行走查仍在收敛。
7. 没有 SMP、KASLR、SMEP/SMAP/PAN、完整用户指针校验或安全审计；不要用于生产或敏感数据。

## 目录

```text
bootloader/        UEFI 引导器（common/x86_64/ia32/arm64）
kernel/            内核：arch、core、mm、fs、drivers、compat
desktop 可选      XinM_Desktop 外部仓库（DESKTOP_DIR）
userland/          init 与 Shell（三架构）
tools/             mkexfat.py、Linux/Windows 测试程序
docs/              架构、构建、测试、状态、截图与运行日志
dist/              发布 ZIP 与 SHA-256
```

## 许可

见 [LICENSE](LICENSE)。第三方字体许可见 [docs/fonts/LICENSE-DejaVu.txt](docs/fonts/LICENSE-DejaVu.txt)。
