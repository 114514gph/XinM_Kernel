# XinM_OS 开机第一屏（UEFI boot splash）

开机第一屏由自研 UEFI 引导器绘制，不依赖 GRUB、systemd 或桌面环境。

## 位置

- 实现：`bootloader/x86_64/splash.c`
- 调用：`bootloader/x86_64/main.c`，在 GOP 选模成功之后、建立内核页表之前
- 资源：`bootloader/assets/bootlogo1920.bgra`、`bootlogo1280x800.bgra`、`bootlogo1280.bgra`、`bootlogo1024.bgra`
- 生成脚本：`tools/mkbootlogo.py`（同一份布局按高度等比渲染三种分辨率）
- 静态预览：`bootloader/assets/bootlogo-static-1920x1080.png` 等三张

## 文案

画面上只有 M 字标与 `XinM OS` 字标，没有任何副标题、版本号或口号；除非明确要求，不往开机画面加文字。

## 分辨率

只接受与资源完全匹配的模式：

| 模式 | 资源 | 字节数 |
|---|---|---|
| 1920×1080 | `bootlogo1920.bgra` | 8,294,400 |
| 1280×800 | `bootlogo1280x800.bgra` | 4,096,000 |
| 1280×720 | `bootlogo1280.bgra` | 3,686,400 |
| 1024×768 | `bootlogo1024.bgra` | 3,145,728 |

其他分辨率不会画 splash，回退到文本控制台。

## 绘制方式

- 直接写入 `boot_info_t.fb_phys` 指向的线性 framebuffer，按 `fb_pitch` 逐行拷贝 BGRA。
- 不使用 GOP `Blt`：QEMU/OVMF 的 stdvga 上 `Blt` 可能返回成功但画面不落到可见扫描输出，实测会黑屏。
- 进度条按高度等比：`w=H*430/1080`、`h=H*4/1080`、`y=H*964/1080`，水平居中；与烘焙进静态图的轨道严格对齐，填充色 `#A855F7`。
- 进度按 8 个 loader stage 推进，交接内核时到 100%。

## 交接

- 成功后设置 `XINM_BOOT_FLAG_SPLASH`（`boot_info_t.reserved` 的 bit 0）。
- 内核 `console_early_init` 看到该标志时不清屏、不覆盖 bootloader 画面，日志改走 COM1。
- 无桌面的 headless 构建在约 2 秒后交回文本控制台；带 `XINM_DESKTOP` 的构建由合成器接管 framebuffer。

## 实测

QEMU 6.2 + OVMF 4M + stdvga，1920×1080：

![XinM OS boot splash](screenshots/bootlogo-qemu.png)

## 构建

```sh
make x64 -j2 BUILD=build-boot
make image BUILD=build-boot
```

`make image` 会用 `mcopy` 把四份 `.bgra` 放到 ESP 的 `\EFI\XinM\` 下。
