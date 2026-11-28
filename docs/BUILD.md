# 构建 XinM_Kernel 0.2

## 环境

Ubuntu/Debian 系，root 或可安装软件包：

```sh
sudo apt-get update
sudo apt-get install -y clang lld nasm make python3 \
  qemu-system-x86 qemu-system-arm ovmf ovmf-ia32 aavmf \
  mtools dosfstools gcc-12-multilib gcc-aarch64-linux-gnu \
  mingw-w64
```

说明：

- x86_64 内核用 `gcc -m64`，i686 用 `gcc -m32`（需要 multilib）。
- ARM64 交叉编译器为 `aarch64-linux-gnu-gcc`。
- Windows 测试 PE 用 `x86_64-w64-mingw32-gcc`。
- QEMU 固件路径见 `Makefile` 与 `docs/TESTING.md`；不同发行版路径可能略有差异。

## 构建

```sh
git clone <repo> XinM_Kernel
cd XinM_Kernel
make all
make image-all
make data
make linux-test
make win-test
```

`make all` 生成：

```text
build/x64/xinm_x86_64.elf   build/x64/BOOTX64.EFI   build/x64/init_x86_64.elf
build/i686/xinm_i686.elf    build/i686/BOOTIA32.EFI build/i686/init_i686.elf
build/arm64/xinm_arm64.elf  build/arm64/BOOTAA64.EFI build/arm64/init_arm64.elf
```

`make image-all` 生成 `build/esp-x64.img`（64 MiB）、`build/esp-ia32.img`（96 MiB）、`build/esp-arm64.img`（96 MiB）。  
`make data` 生成 128 MiB exFAT 数据盘；如果 `build/data.img` 已存在，先删除再重建。

## 单独目标

```sh
make x64       # 仅 x86_64 内核与引导器
make ia32      # i686 内核 + IA32 引导器
make arm64     # ARM64 内核与引导器
make image     # x64 ESP
make image-ia32
make image-arm64
make clean     # 清空 build（会删除 build/data.img，需要重新 make data）
```

## 测试程序

```sh
make linux-test   # build/linux-hello，静态 ELF64，放入 ESP /bin/LXHELLO.BIN
make win-test     # build/win-hello.exe，PE32+，放入 ESP /bin/WINH.EXE（x64 image）
```

测试 ELF/PE 的源文件在 `tools/linux_hello.S`、`tools/win/win_hello.c`；它们只用于验证加载器，不是通用运行时。

## 常见问题

- `aarch64-linux-gnu-gcc: not found`：安装 `gcc-aarch64-linux-gnu`，或建立交叉编译器符号链接。
- `x86_64-w64-mingw32-gcc: not found`：安装 `mingw-w64`；没有它时 `make all` 仍可完成，`make image` 会跳过 Windows 测试程序。
- `make data` 未重建：脚本只在文件不存在时生成；执行 `rm -f build/data.img && make data`。
- 32 位链接缺少 `libgcc.a`：确认 `/usr/lib/gcc/x86_64-linux-gnu/11/32/libgcc.a` 存在（`gcc-12-multilib` 提供）。
