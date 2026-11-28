# XinM_Kernel 0.2 测试指南

以下命令在 Ubuntu 22.04/24.04、QEMU 6.2+ 上验证过。固件路径可按发行版调整。

## 准备

```sh
make all
make image-all
make data
```

如果 `build/data.img` 已存在且需要重新生成：

```sh
rm -f build/data.img
make data
```

## x86_64

```sh
cp /usr/share/OVMF/OVMF_VARS_4M.fd /tmp/vars-x64.fd
qemu-system-x86_64 -machine q35 -cpu max -m 1024 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=/tmp/vars-x64.fd \
  -drive if=virtio,format=raw,file=build/esp-x64.img \
  -drive if=virtio,format=raw,file=build/data.img \
  -serial mon:stdio -display none
```

预期：`XinM_Kernel 0.2.0 (Nexus) - x86_64`，14 个 `[ OK ]`，`XinM> ` 提示符。  
依次执行：

```text
uname
mountinfo
ls /mnt/data
cat /mnt/data/README.TXT
write /mnt/data/TEST.TXT hello
cat /mnt/data/TEST.TXT
linux /mnt/esp/bin/LXHELLO.BIN
win /mnt/esp/bin/WINH.EXE
x64test /mnt/esp/bin/LXHELLO.BIN
compat
ps
```

预期关键输出：

```text
sysname : XinM_OS
release : 0.2.0
machine : x86_64
Hello from a real static Linux ELF running under XinM_OS.
Hello from a real Windows PE running under XinM_OS.
x64emu: program exited with 0
```

## i686（纯 32 位 CPU）

```sh
cp /usr/share/OVMF/OVMF32_VARS_4M.fd /tmp/vars-i686.fd
qemu-system-x86_64 -machine q35 -cpu qemu32 -m 512 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF32_CODE_4M.secboot.fd \
  -drive if=pflash,format=raw,file=/tmp/vars-i686.fd \
  -drive if=virtio,format=raw,file=build/esp-ia32.img \
  -drive if=virtio,format=raw,file=build/data.img \
  -serial mon:stdio -display none
```

预期 `machine : i686`；`x64test /mnt/esp/bin/LXHELLO.BIN` 输出 Linux 测试字符串并 `x64emu: program exited with 0`。  
`linux` / `win` 在 i686 上应分别输出 `linux: cannot load ELF` / `win: cannot load PE`，这是当前能力边界，不是隐藏失败。

## IA32 长模式提升

```sh
cp /usr/share/OVMF/OVMF32_VARS_4M.fd /tmp/vars-long.fd
qemu-system-x86_64 -machine q35 -cpu max -m 512 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF32_CODE_4M.secboot.fd \
  -drive if=pflash,format=raw,file=/tmp/vars-long.fd \
  -drive if=virtio,format=raw,file=build/esp-ia32.img \
  -drive if=virtio,format=raw,file=build/data.img \
  -serial mon:stdio -display none
```

预期：固件是 32 位 OVMF，但用户态 `Running on XinM_OS 0.2.0 (x86_64)`；说明 IA32 引导器已检测长模式并加载 x64 内核。

## ARM64

```sh
cp /usr/share/AAVMF/AAVMF_VARS.fd /tmp/vars-arm.fd
qemu-system-aarch64 -machine virt -cpu cortex-a57 -m 1024 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.fd \
  -drive if=pflash,format=raw,file=/tmp/vars-arm.fd \
  -drive if=none,id=data,format=raw,file=build/data.img \
  -device virtio-blk-device,drive=data,bootindex=2 \
  -drive if=none,id=esp,format=raw,file=build/esp-arm64.img \
  -device virtio-blk-device,drive=esp,bootindex=1 \
  -device ramfb -serial mon:stdio -display none
```

预期 `XinM_Kernel 0.2.0 (Nexus) - arm64`、exFAT 挂载 `/mnt/data`、demo 列出 README.TXT/HELLO.TXT。  
注意：部分 QEMU/AAVMF 组合下交互式 Shell 输入不稳定；以启动日志和 demo 为准，0.3 继续修。

## FAT12/FAT16 只读

```sh
rm -f /tmp/fat16.img
truncate -s 64M /tmp/fat16.img
mkfs.fat -F 16 -n XINMF16 /tmp/fat16.img
printf 'FAT16 read-only test\nline two\n' > /tmp/F16.TXT
mcopy -i /tmp/fat16.img /tmp/F16.TXT ::/F16.TXT
```

把上面的 x64 QEMU 命令中 `build/data.img` 换成 `/tmp/fat16.img`。预期：

```text
[fat16] virtio1 mounted at /mnt/data read-only, 32695 clusters of 2048 bytes
ls /mnt/data → F16.TXT
cat /mnt/data/F16.TXT → FAT16 read-only test / line two
write /mnt/data/X.TXT nope → write: cannot open
```

## 截图

QEMU 加 `-monitor tcp:127.0.0.1:4471,server,nowait`，然后用 HMP：

```text
screendump /tmp/shot.ppm
```

PPM 可用 Pillow/ImageMagick 转 PNG。仓库内 `docs/screenshots/*-0.2.png` 就是这样生成的。

## 回归记录

- `docs/logs/run-x64.log`：x64 启动、exFAT、Linux ELF、PE32+、x64emu、ps。
- `docs/logs/run-i686.log`：i686 启动、x64emu、兼容层失败边界、ps。
- `docs/logs/run-arm64.log`：ARM64 启动、exFAT demo。
- `docs/logs/run-ia32-long.log`：IA32→x64 长模式提升。
