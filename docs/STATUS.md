# XinM_Kernel 0.3.0 (Nexus) 状态

日期：2026-11-28  
工程根：`XinM_Kernel`（桌面为独立仓库 `XinM_Desktop`，集成仓为 `XinM_OS`）

## 结论

0.3.0 在三架构启动、图形桌面、FAT 写能力上完成一轮可验证交付：1920×1080 TTF 桌面在 QEMU 实拍可交互；FAT12/FAT16 支持创建/写入/删除；FAT32 支持 create/unlink；exFAT 支持递归删除。NTFS 与 ReFS 仍未实现，不能把 0.3 宣称为“全文件系统兼容”。

## 实测矩阵

| 场景 | 命令/配置 | 结果 |
|---|---|---|
| x86_64 图形桌面 | OVMF 4M + `-vga std` + `DESKTOP_DIR` | `[desktop] framebuffer 1920x1080, ttf on`，三窗口/任务栏/开始菜单可交互 |
| x86_64 headless | `make BUILD=build-h image` | 14 阶段启动 OK，ring3 Shell 正常 |
| x86_64 FAT32 create/unlink | `write/ls/cat/rm /mnt/esp/FATTEST.TXT` | 写入、读取、删除均通过 |
| FAT12 读写 | 1.44 MiB FAT12 盘挂 `/mnt/data` | `cat/write/mkdir/touch/rm` 全部通过 |
| FAT16 读写 | 32 MiB FAT16 盘挂 `/mnt/data` | `cat/write/mkdir/touch/rm` 全部通过 |
| exFAT 递归删除 | `mkdir D1/D2` + 写文件 + `rm D1` | 子目录与文件全部删除，根目录恢复 |
| Linux ELF | `linux /mnt/esp/bin/LXHELLO.BIN` | 静态 ELF64 运行并输出 |
| Windows PE32+ | `win /mnt/esp/bin/WINH.EXE` | 最小 Win32 console 导入层运行 |
| x64emu | `x64test /mnt/esp/bin/LXHELLO.BIN` | 解释执行并退出 0 |
| i686 / ARM64 | 0.2 回归路径 | 启动与基础 Shell 仍可用；未在本轮重跑桌面 |

截图：[桌面](screenshots/x86_64-desktop-0.3.png)、[开始菜单](screenshots/x86_64-desktop-start-0.3.png)。  
QEMU 串口验证记录：`docs/logs/run-fat12-0.3.log`、`docs/logs/run-fat16-0.3.log`、`docs/logs/run-fat32-0.3.log`、`docs/logs/run-exfat-0.3.log`（由本轮 QEMU 输出整理）。

## 0.3.0 新增/修复

- 新增独立 `XinM_Desktop` 图形桌面：1920×1080 合成器、TTF 字体、窗口管理器、任务栏、开始菜单、文件管理器、终端、编辑器、设置、计算器、图片查看器、时钟、存储挂件、三主题。
- 内核 `DESKTOP_DIR` 外部组件构建；无桌面时保持 headless 内核。
- FAT12/FAT16 读写、创建、删除、扩展写；FAT 双副本同步。
- FAT32 create/unlink、目录项写入、簇链释放。
- exFAT 递归目录删除。
- UEFI GOP 1920×1080 优先选择与回退链。

## 未完成 / 下一步

1. NTFS 完整语义（日志、压缩、加密、配额、系统根）与 ReFS 完整读写；两者均未实现。
2. Linux `clone`、PIE、动态链接器与更多 syscall。
3. Windows PE32、GUI、msvcrt、TLS、SEH 与更完整的 kernel32。
4. x64emu SSE/AVX/AVX2 与更完整 opcode 覆盖。
5. 桌面 Unicode shaping、文本选择/滚动、窗口动画/透明度、GPU 加速。
6. 安全加固：用户指针校验、W^X、SMEP/SMAP/PAN、KASLR。
