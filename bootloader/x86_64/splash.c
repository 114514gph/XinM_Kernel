/*
 * XinM_Kernel - x86_64 UEFI boot splash
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 *
 * The splash is drawn after GOP mode selection and before kernel page
 * tables are built.  It writes pixels straight into the linear framebuffer
 * because OVMF's GOP Blt on QEMU stdvga reports success without always
 * reaching the visible scanout.
 */
#include "../include/loader.h"

static EFI_GRAPHICS_OUTPUT_PROTOCOL *g_splash_gop;
static UINT8 *g_splash_fb;
static UINTN g_splash_pitch;
static unsigned g_splash_w, g_splash_h;
static UINT32 g_splash_format;
static int g_splash_active;

static inline void outb(unsigned short port, unsigned char v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline unsigned char inb(unsigned short port)
{
    unsigned char v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

void xinm_serial_init(void)
{
    outb(0x3F9, 0x00);
    outb(0x3FB, 0x80);
    outb(0x3F8, 0x01);
    outb(0x3F9, 0x00);
    outb(0x3FB, 0x03);
    outb(0x3FA, 0xC7);
    outb(0x3FC, 0x0B);
}

void xinm_serial_puts(const char *s)
{
    while (*s) {
        while ((inb(0x3FD) & 0x20) == 0) { }
        outb(0x3F8, (unsigned char)*s++);
    }
}

static const CHAR16 *asset_path(UINT32 w, UINT32 h, UINTN *need)
{
    if (w == 1920 && h == 1080) { *need = 1920u * 1080u * 4u; return L"\\EFI\\XinM\\bootlogo1920.bgra"; }
    if (w == 1280 && h == 800)  { *need = 1280u * 800u * 4u;  return L"\\EFI\\XinM\\bootlogo1280x800.bgra"; }
    if (w == 1280 && h == 720)  { *need = 1280u * 720u * 4u;  return L"\\EFI\\XinM\\bootlogo1280.bgra"; }
    if (w == 1024 && h == 768)  { *need = 1024u * 768u * 4u;  return L"\\EFI\\XinM\\bootlogo1024.bgra"; }
    return 0;
}

static void splash_put_rect(unsigned x, unsigned y, unsigned w, unsigned h, UINT32 color)
{
    if (!g_splash_active || !g_splash_fb || !g_splash_pitch)
        return;
    if (g_splash_format == XINM_FB_RGBX8)
        color = (color & 0xFF00FF00u) | ((color & 0xFFu) << 16) | ((color >> 16) & 0xFFu);
    for (unsigned yy = 0; yy < h; yy++) {
        UINT32 *row = (UINT32 *)(g_splash_fb + (UINTN)(y + yy) * g_splash_pitch);
        for (unsigned xx = 0; xx < w; xx++)
            row[x + xx] = color;
    }
}

static void spl_progress(unsigned stage, unsigned total)
{
    if (!g_splash_active || !g_splash_w || !g_splash_h || !total)
        return;

    /* Bar geometry is keyed to height so 4:3 keeps the same optical
       weight as 16:9, and centred on width to match the baked asset. */
    unsigned barw = (g_splash_h * 430u) / 1080u;
    unsigned barh = (g_splash_h * 4u) / 1080u;
    if (barh < 2) barh = 2;
    if (barw > g_splash_w) barw = g_splash_w;

    unsigned x = (g_splash_w - barw) / 2;
    unsigned y = (g_splash_h * 964u) / 1080u;
    unsigned fillw = (barw * stage) / total;
    if (!fillw) return;
    if (fillw > barw) fillw = barw;

    splash_put_rect(x, y, fillw, barh, 0xFFA885F7u); /* BGRA #A855F7 */
}

void boot_splash_progress(unsigned stage, unsigned total)
{
    spl_progress(stage, total);
}

EFI_STATUS boot_splash_init(EFI_SYSTEM_TABLE *st, EFI_FILE_PROTOCOL *root,
                            const boot_info_t *bi)
{
    static EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = 0;
    EFI_STATUS s = st->BootServices->LocateProtocol(&gop_guid, 0, (void **)&gop);
    if (EFI_ERROR(s) || !gop || !bi->fb_width || !bi->fb_height || !bi->fb_phys)
        return EFI_NOT_FOUND;

    UINTN need = 0;
    const CHAR16 *path = asset_path(bi->fb_width, bi->fb_height, &need);
    if (!path) return EFI_UNSUPPORTED;

    void *buf = 0;
    UINTN size = 0;
    s = loader_read_file(root, path, &buf, &size, 0);
    if (EFI_ERROR(s) || size < need) {
        if (buf) loader_free_pool(buf);
        return EFI_LOAD_ERROR;
    }

    UINT8 *dst = (UINT8 *)(UINTN)bi->fb_phys;
    const UINT8 *src = (const UINT8 *)buf;
    for (UINT32 yy = 0; yy < bi->fb_height; yy++) {
        const UINT32 *srow = (const UINT32 *)(src + (UINTN)yy * bi->fb_width * 4u);
        UINT32 *drow = (UINT32 *)(dst + (UINTN)yy * bi->fb_pitch);
        for (UINT32 xx = 0; xx < bi->fb_width; xx++) {
            UINT32 px = srow[xx];
            if (bi->fb_format == XINM_FB_RGBX8)
                px = (px & 0xFF00FF00u) | ((px & 0xFFu) << 16) | ((px >> 16) & 0xFFu);
            drow[xx] = px;
        }
    }
    loader_free_pool(buf);

    g_splash_gop = gop;
    g_splash_fb = dst;
    g_splash_pitch = bi->fb_pitch;
    g_splash_w = bi->fb_width;
    g_splash_h = bi->fb_height;
    g_splash_format = bi->fb_format;
    g_splash_active = 1;
    return EFI_SUCCESS;
}
