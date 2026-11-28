# XinM_Kernel 路线图

## 0.2.0 Nexus（当前，2026-11-28）

- 三架构 UEFI 启动与 14 阶段日志。
- FAT32 读写、exFAT 读写、FAT12/16 只读。
- x86_64 Linux 静态 ELF 与基础 syscall。
- PE32+ 最小 Win32。
- i686 x64emu 实测。
- IA32 长模式提升。
- 截图、串口日志、ZIP 与 GitHub 发布。

## 0.3.0（下一版，文件系统主线）

优先级从高到低：

1. **NTFS 只读驱动**：boot sector、MFT、属性、runlist、根目录索引；先保证 `ls/cat` 可验证，再讨论写。
2. **NTFS 系统根**：把内核与 init 从 ramfs 迁到 NTFS 卷；保留 FAT32 ESP 作为 UEFI 启动分区。
3. **ReFS 可行性验证**：规格不公开，先做 detect + 明确 `ENOTSUP`，不承诺读写；若无法可靠实现，文档明确“不支持”。
4. FAT12/16 写支持；FAT32 create/unlink；exFAT 递归目录删除与簇回收。
5. Linux `clone`、PIE/动态链接器、更多 syscall；Windows PE32/GUI/msvcrt；x64emu SSE/AVX。
6. ARM64 Shell 输入稳定性、SMP、安全加固。

## 0.4.0（候选）

- 网络栈、更多 virtio 设备、用户态动态链接、包管理/内置库、安装器。
- 统一 FS 抽象支持多卷挂载与持久化系统根。

## 不做/不承诺

- 纯 32 位 CPU 原生执行 x86-64（只能经 x64emu 解释部分程序）。
- ReFS 作为可靠系统盘（在规格与写支持未落实前不承诺）。
- 把“能识别文件系统签名”当作“完整读写兼容”。
