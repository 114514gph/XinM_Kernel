# XinM_Kernel 0.2 架构

## 总览

```text
UEFI firmware
   ↓
BOOTX64.EFI / BOOTIA32.EFI / BOOTAA64.EFI   （自研 UEFI 应用）
   ↓  读取 ESP：/EFI/XinM/xinm_<arch>.elf + init_<arch>.elf
BootInfo（内存映射、framebuffer、RSDP、initrd 物理地址）
   ↓
XinM_Kernel（x86_64 / i686 / ARM64）
   ↓
VFS + exFAT/FAT32/FAT12 + virtio-blk
   ↓
ring3（x86）/ EL0（ARM64）init → Shell
   ↓
Linux ELF / PE32+ / x64emu 兼容层（按架构启用）
```

## 引导器

- `bootloader/common/util.c`：UEFI 文件读取、ELF 加载、内存分配、`loader_stage()`。
- `bootloader/x86_64/main.c`：x64 页表、ExitBootServices、跳转内核。
- `bootloader/ia32/main.c`：先检测 CPUID 长模式；支持时构建 x86_64 页表加载 64 位内核，否则构建 PAE/i686 页表加载 32 位内核；两种情况都输出加载内核、加载 init、建页表、抓取内存映射、进入内核阶段。
- `bootloader/arm64/main.c`：TTBR0/TTBR1 页表、MMU 开启、跳转 EL1 内核。

`loader_stage()` 使用 `char buf[16]` 拼 `[boot] NN ...`，避免旧的 8 字节缓冲区溢出。

## 内核启动

`kernel/core/kmain.c` 在 `sched_start()` 之前调用 `boot_stage()`：

1. UEFI handoff / BootInfo 校验
2. PMM
3. VMM
4. slab heap
5. GDT/IDT/PIC/timer
6. scheduler core
7. block layer
8. PCI 枚举
9. virtio-blk
10. VFS
11. 挂载文件系统
12. 加载 init ELF
13. 创建 worker 任务
14. 启动抢占式调度

`kernel/core/bootlog.c` 保存每个阶段状态，最后打印 14 行 `[ OK ]` 汇总。x86_64/i686/ARM64 均使用同一套阶段编号。

## 内存

- x86_64：4 级页表，direct map `0xFFFF800000000000`，kernel `0xFFFFFFFF80000000`。
- i686：PAE 3 级页表，direct map `0xE0000000`（512 MiB 窗口），kernel `0xC0000000`。
- ARM64：TTBR1 内核空间、TTBR0 用户空间；EL0 入口由异常返回框架建立。
- `kernel/mm/heap.c`：slab + 多页 large 分配；没有 4096 字节 size class，4096 走多页路径。
- 用户地址空间：`vmm_new_address_space()` / `vmm_destroy_address_space()`；当前销毁只回收页表，用户数据页回收仍需补齐。

## 调度与系统调用

- 优先级轮转调度，idle 优先级 31；`task_exit()` 标记 ZOMBIE，idle 循环调用 `task_reap_zombies()` 回收任务结构与内核栈。
- 原生向量 `0x80`；Linux `0x81`；Win32 `0x82`。
- x86_64 Linux 使用 `SYSCALL` 指令，`syscall_entry.S` 切换内核栈、保存用户上下文，`exception_dispatch` 路由到 `linux_syscall_dispatch`。
- PE 导入 stub 每项 16 字节：`mov eax,id; int 0x82; ret`，位于用户可执行 stub 页。

## 文件系统

- VFS 统一节点/ops，路径解析、cwd、fd 表在 `kernel/fs/vfs.c`。
- FAT32：8.3 短名、FAT 链、扩展写；ESP 挂载 `/mnt/esp`。
- exFAT：boot region 校验、FAT、allocation bitmap、file set、UTF-16 名称、连续/FAT 链、创建/删除；数据盘挂载 `/mnt/data`。
- FAT12/16：固定根目录、12/16 位 FAT 表、只读。
- 系统根 ramfs：`/etc/motd`、`/hello.txt` 等演示文件。

## 兼容层

### Linux

`linux_load_elf()` 只接受 ELF64 `ET_EXEC`/`EM_X86_64`，映射 PT_LOAD，构建 Linux 初始栈（argc/argv/envp/auxv，AT_PHDR/AT_ENTRY/AT_RANDOM）。`arch_prctl(ARCH_SET_FS)` 保存 `fs_base`，调度时写 MSR `0xC0000100`，为静态 glibc TLS 提供基础。

### Windows

`win32_load_pe()` 解析 DOS/NT、节表、导入表，按 ImageBase 映射，写 IAT；导出函数按 ID 分派。当前是 console 子系统，不是完整 Win32。

### x64emu

`x64emu_run_elf()` 读取 ELF PT_LOAD 区间，建立 1 MiB 模拟栈，逐条解释 x86-64 指令；`syscall` 模拟 write/exit/getpid。未实现 opcode 立即报错并终止。它是“纯 32 位 CPU 运行部分 64 位程序”的受控路径，不承诺运行任意 x86-64 二进制。

## 用户态

`userland/init/main.c` 是共享 Shell；`userland/lib/lib.c` 提供 syscall 包装。启动 demo 打印 uname、根目录、motd、数据盘、sysinfo，然后进入 `XinM>` 提示符。Shell 支持 native/bash/cmd/powershell 别名模式。
