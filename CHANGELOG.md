# Changelog

## 0.3.0 (Nexus) - 2026-11-28

### Added

- 独立 `XinM_Desktop` 图形桌面仓：1920×1080 内核态合成器、TTF 矢量字体、窗口管理器、任务栏、开始菜单、文件管理器、终端、文本编辑器、设置、计算器、图片查看器、时钟与桌面挂件。
- 内核通过 `DESKTOP_DIR` 以外部组件链接桌面；未设置时保持 headless 内核 + ring3 Shell 构建。
- `XinM_OS` superproject：用 git submodule 引用 `XinM_Kernel` 与 `XinM_Desktop`，一条命令构建带桌面的镜像。
- FAT12/FAT16 从只读扩展为读写：创建、删除、扩展写、子目录与 FAT 双副本同步。
- FAT32 增加 create/unlink、8.3 短名目录项写入与簇链释放。
- exFAT 目录删除改为递归删除，先清空子项再释放目录簇。
- x86_64 UEFI 引导器优先选择 1920×1080 GOP 模式，失败时回退 1280×800/1280×720/1024×768。
- 桌面截图 `x86_64-desktop-0.3.png` 与开始菜单截图。

### Fixed

- 桌面字体从 8×16 点阵改为 TTF 矢量渲染，修复 1920×1080 下字体模糊、窗口坐标错位与溢出。
- 修复桌面 `kmalloc` 隐式声明导致的 32 位指针截断与字体加载 page fault。
- 桌面对象单独启用 SSE2，内核其余代码保持 `-mno-sse`。
- 修复 `rgba()` BGR 通道交换导致的颜色错误。
- 编辑器按行渲染并处理 `\r`，Enter 插入换行而不是立即保存。

### Known limitations

- NTFS 完整语义（日志、压缩、加密、配额）与 NTFS 系统根未实现；ReFS 完整读写未实现。不能声称“全文件系统兼容”。
- Linux 仅 x86_64 静态 ET_EXEC；Windows 仅 PE32+ console 最小导入层；x64emu 仍无 SSE/AVX。
- 桌面仍无 Unicode shaping、窗口透明度/动画、文本选择/滚动与 GPU 加速。

## 0.2.0 (Nexus) - 2026-11-28

### Added

- 自研 UEFI 引导器三架构启动日志补全：IA32 增加加载内核 ELF、加载 init、建 x64/i686 页表、进入内核；ARM64 增加建页表、进入内核。
- 内核统一 14 阶段 `bootlog`，`kmain` 在 `sched_start()` 前输出 `[boot 01]…[boot 14]` 与 `[ OK ]` 汇总。
- exFAT 读写驱动与 `tools/mkexfat.py`；数据盘 `/mnt/data`，支持创建/删除/复制/扩展写。
- FAT12/FAT16 只读驱动 `kernel/fs/fat12.c`；FAT32/exFAT 失败后自动回退。
- x86_64 Linux personality：ELF64 ET_EXEC 加载、初始栈、SYSCALL 入口与基础系统调用。
- PE32+ 加载器与最小 Win32 导入层：IAT、用户 stub、`int 0x82`、kernel32 基础函数。
- x64emu 指令解释器与 `SYS_X64TEST` / Shell `x64test`；i686 构建包含解释器。
- Shell `mountinfo`；`compat` 文案与实测状态一致。

### Fixed

- `loader_stage()` 的 `char buf[8]` 溢出改为 `char buf[16]`。
- `vfs_get_page()` 返回物理地址未屏蔽 NX 位导致 `0x7fff8000...` 非规范地址 GP。
- 4096 字节堆 size class 导致 `cache_grow` count=0；移除该类，4096 走多页 large 分配。
- PE IAT 读取双重页内偏移，导致导入 stub 未改写并跳到错误地址。
- Linux 初始栈 argv/envp/AT_RANDOM 误写内核指针。
- 僵尸任务不回收；idle 循环调用 `task_reap_zombies()`，`ps` 恢复干净。
- 旧版 motd/版本号/`compat` 文案不同步。

### Known limitations

- NTFS/ReFS 驱动未实现；系统根仍是 ramfs。不能声称“全 NTFS/ReFS/FAT 读写”。
- FAT12/16 只读；FAT32 无 create/unlink；exFAT 目录 `rm` 非递归。
- Linux 仅 x86_64 静态 ET_EXEC；Windows 仅 PE32+ console 最小导入层。
- x64emu 仅指令子集，无 SSE/AVX；ARM64 Shell 输入在部分 QEMU 配置下不稳定。
- 无 SMP、KASLR、SMEP/SMAP/PAN、完整用户指针校验。

## 0.1.0 (Genesis) - 2026-11-28

- 初始三架构 UEFI 引导器、内核骨架、VFS/FAT32、ring3/EL0 init/Shell、QEMU 回归与首个 ZIP。
