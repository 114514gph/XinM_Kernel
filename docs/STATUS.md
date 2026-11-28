# XinM_Kernel 0.2.0 (Nexus) 状态

日期：2026-11-28  
工程根：`XinM_Kernel`

## 结论

0.2.0 已完成三架构启动、统一 14 阶段启动日志、FAT32/exFAT 数据盘、FAT12/16 只读挂载、x86_64 Linux 静态 ELF、PE32+ 最小 Win32、i686 x64emu 实测，以及 IA32 长模式提升。NTFS/ReFS 未实现，不能把 0.2 宣称为“全文件系统兼容”。

## 实测矩阵

| 场景 | 命令/配置 | 结果 |
|---|---|---|
| x86_64 UEFI 启动 | OVMF 4M + `-cpu max` | `XinM_Kernel 0.2.0 (Nexus) - x86_64`，14 阶段全部 OK |
| x86_64 exFAT | `ls/cat/write/mkdir/cp/rm /mnt/data` | 读写、建目录、复制、删除通过 |
| x86_64 Linux ELF | `linux /mnt/esp/bin/LXHELLO.BIN` | 输出 `Hello from a real static Linux ELF running under XinM_OS.` |
| x86_64 PE32+ | `win /mnt/esp/bin/WINH.EXE` | 输出 `Hello from a real Windows PE running under XinM_OS.`，导入 ExitProcess/GetStdHandle/WriteFile |
| x86_64 x64emu | `x64test /mnt/esp/bin/LXHELLO.BIN` | 解释执行并 `program exited with 0` |
| i686 32 位启动 | OVMF32 + `-cpu qemu32` | `XinM_Kernel 0.2.0 (Nexus) - i686`，14 阶段全部 OK |
| i686 x64emu | `x64test /mnt/esp/bin/LXHELLO.BIN` | 通过；纯 32 位 CPU 上解释执行 x86-64 测试 ELF |
| i686 Linux/Windows | `linux` / `win` | 明确 `cannot load`，未伪装成功 |
| ARM64 启动 | AAVMF + `cortex-a57` | `XinM_Kernel 0.2.0 (Nexus) - arm64`，14 阶段全部 OK |
| ARM64 exFAT | demo `ls /mnt/data` | 列出 README.TXT/HELLO.TXT；exFAT 挂载日志正常 |
| IA32 长模式提升 | OVMF32 + `-cpu max` | 用户态显示 `Running on XinM_OS 0.2.0 (x86_64)` |
| FAT16 只读 | 64 MiB FAT16 盘 + `ls/cat` | 列出并读取 `F16.TXT`；`write` 返回 `cannot open` |

截图：[x86_64](screenshots/x86_64-0.2.png)、[i686](screenshots/i686-0.2.png)、[arm64](screenshots/arm64-0.2.png)、[IA32→x64](screenshots/ia32-to-x64-0.2.png)。  
串口日志：[x64](logs/run-x64.log)、[i686](logs/run-i686.log)、[arm64](logs/run-arm64.log)、[IA32 长模式](logs/run-ia32-long.log)。

## 0.2.0 新增/修复

- 新增 `kernel/fs/exfat.c`、`tools/mkexfat.py`，数据盘挂载到 `/mnt/data`。
- 新增 `kernel/fs/fat12.c`，FAT12/16 只读，作为 exFAT/FAT32 失败后的回退。
- 新增 Linux x86_64 personality 与 `SYSCALL` 入口、ELF64 加载器和初始栈。
- 新增 PE32+ 加载器与 Win32 导入 stub，IDT 向量 `0x82`。
- 新增 x64emu 解释器与 `SYS_X64TEST`；i686 构建加入解释器源。
- 新增 14 阶段 `bootlog`，三架构均在 `sched_start()` 前输出。
- 修复 `loader_stage()` 的 `char buf[8]` 溢出为 `char buf[16]`。
- 修复 `vfs_get_page()` 返回物理地址未屏蔽 NX 位导致的非规范地址 GP。
- 移除 4096 字节堆 size class，改为多页 large 分配，避免 `cache_grow` count=0。
- 修复 PE IAT 双重页内偏移，Windows PE 可正确跳到导入 stub。
- 修复 Linux 初始栈 argv/envp/AT_RANDOM 误写内核指针。
- 实现僵尸任务回收，`ps` 不再长期显示 worker/子进程 ZOMBIE。

## 未完成 / 下一步

1. NTFS 只读/读写驱动与 NTFS 系统根（0.3 主线）。
2. ReFS 实验性只读或明确“不支持”边界（规格不公开，需先做可行性验证）。
3. FAT12/FAT16 写支持；FAT32 create/unlink；exFAT 目录递归删除。
4. Linux `clone`、PIE/动态链接器、更多 syscall；Windows PE32/GUI/msvcrt。
5. x64emu SSE/AVX 与更完整的 opcode 覆盖；ARM64 Shell 输入稳定性。
6. 安全加固：用户指针校验、W^X、SMEP/SMAP/PAN、KASLR。
