/*
 * XinM_Kernel - early console: 16550 serial + linear framebuffer text
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#include "console.h"
#include "arch.h"
#include "boot.h"
#include "io.h"
#include "string.h"
#include "uart.h"
#include "irq.h"

extern const u8 font8x16[95][16];

#define FONT_W 8
#define FONT_H 16

static u32 *g_fb;
static u32 g_fb_pitch;
static u32 g_fb_w, g_fb_h;
static u32 g_cols, g_rows;
static u32 g_cx, g_cy;
static int g_fb_format;
static int g_text_enabled = 1;
static u8 g_fg = 7, g_bg = 0;

static char g_input[256];
static volatile u32 g_in_head, g_in_tail;

static const u32 palette[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

static inline u32 pack_color(u8 idx)
{
    u32 c = palette[idx & 15];
    u8 r = (u8)(c >> 16), g = (u8)(c >> 8), b = (u8)c;
    if (g_fb_format == XINM_FB_BGRX8)
        return (u32)b | ((u32)g << 8) | ((u32)r << 16);
    return (u32)r | ((u32)g << 8) | ((u32)b << 16);
}

static void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u8 color)
{
    u32 c = pack_color(color);
    for (u32 yy = y; yy < y + h && yy < g_fb_h; yy++) {
        u32 *row = (u32 *)((u8 *)g_fb + (u64)yy * g_fb_pitch) + x;
        for (u32 xx = 0; xx < w && x + xx < g_fb_w; xx++)
            row[xx] = c;
    }
}

static void fb_scroll(void)
{
    if (!g_fb) return;
    memmove(g_fb, (u8 *)g_fb + g_fb_pitch * FONT_H,
            (size_t)g_fb_pitch * (g_fb_h - FONT_H));
    fb_fill_rect(0, g_fb_h - FONT_H, g_fb_w, FONT_H, g_bg);
}

static void fb_putc(char ch)
{
    if (!g_fb || !g_text_enabled) return;
    if (ch == '\r') { g_cx = 0; return; }
    if (ch == '\n') {
        g_cx = 0;
        if (++g_cy >= g_rows) { fb_scroll(); g_cy = g_rows - 1; }
        return;
    }
    if (ch == '\b') {
        if (g_cx > 0) g_cx--;
        fb_fill_rect(g_cx * FONT_W, g_cy * FONT_H, FONT_W, FONT_H, g_bg);
        return;
    }
    if (ch == '\t') {
        u32 target = (g_cx + 4) & ~3u;
        while (g_cx < target) fb_putc(' ');
        return;
    }
    if ((u8)ch < 32 || (u8)ch > 126) ch = '?';

    const u8 *glyph = font8x16[(u8)ch - 32];
    u32 fg = pack_color(g_fg), bg = pack_color(g_bg);
    u32 px = g_cx * FONT_W, py = g_cy * FONT_H;
    for (u32 row = 0; row < FONT_H; row++) {
        u32 bits = glyph[row];
        u32 *dst = (u32 *)((u8 *)g_fb + (u64)(py + row) * g_fb_pitch) + px;
        for (u32 col = 0; col < FONT_W; col++)
            dst[col] = (bits & (0x80u >> col)) ? fg : bg;
    }
    if (++g_cx >= g_cols) {
        g_cx = 0;
        if (++g_cy >= g_rows) { fb_scroll(); g_cy = g_rows - 1; }
    }
}

void console_early_init(const boot_info_t *bi)
{
    uart_init(bi->uart_phys, bi->uart_type);

    g_fb = (u32 *)bi->fb_virt;
    g_fb_pitch = bi->fb_pitch;
    g_fb_w = bi->fb_width;
    g_fb_h = bi->fb_height;
    g_fb_format = (int)bi->fb_format;
    g_cols = g_fb_w / FONT_W;
    g_rows = g_fb_h / FONT_H;
    g_cx = g_cy = 0;
    g_text_enabled = !(bi->reserved & XINM_BOOT_FLAG_SPLASH);
    if (g_fb && g_fb_w && g_fb_h && g_text_enabled) console_clear();
}

void console_init_full(const boot_info_t *bi)
{
    (void)bi;
}

void console_putc(char c)
{
    uart_putc(c);
    fb_putc(c);
}

void console_write(const char *s)
{
    while (*s) console_putc(*s++);
}

void console_clear(void)
{
    if (!g_fb || !g_text_enabled) return;
    fb_fill_rect(0, 0, g_fb_w, g_fb_h, g_bg);
    g_cx = g_cy = 0;
}

void console_set_color(u8 fg, u8 bg)
{
    g_fg = fg & 15;
    g_bg = bg & 15;
}

u32 console_rows(void) { return g_rows; }
u32 console_cols(void) { return g_cols; }

void *console_fb_base(void) { return g_fb; }
u32 console_fb_width(void) { return g_fb_w; }
u32 console_fb_height(void) { return g_fb_h; }
u32 console_fb_pitch(void) { return g_fb_pitch; }
u32 console_fb_format(void) { return (u32)g_fb_format; }
void console_set_graphics(int on) { g_text_enabled = !on; }

void console_redraw(void)
{
    /* Text is rendered directly; a full redraw is only needed after mode set. */
    console_clear();
}

/* Serial input feed and simple polling queue used by /dev/tty0 */
void console_input_feed(char ch)
{
    u32 next = (g_in_head + 1) % 256;
    if (next != g_in_tail) {
        g_input[g_in_head] = ch;
        g_in_head = next;
    }
}

int console_poll_char(void)
{
    if (g_in_tail == g_in_head) {
        int c = uart_poll_char();
        if (c >= 0) return c;
        return -1;
    }
    char c = g_input[g_in_tail];
    g_in_tail = (g_in_tail + 1) % 256;
    return (int)c;
}
