/*
 * XinM_Kernel - console interface
 * Copyright (c) 2026 MengYou Studio. All rights reserved.
 */
#ifndef XINM_CONSOLE_H
#define XINM_CONSOLE_H

#include "types.h"
#include "../../include/bootinfo.h"

void console_early_init(const boot_info_t *bi);
void console_init_full(const boot_info_t *bi);
void console_putc(char c);
void console_write(const char *s);
void console_clear(void);
void console_set_color(u8 fg, u8 bg);
u32  console_rows(void);
u32  console_cols(void);
void console_redraw(void);
void console_input_feed(char ch);
int  console_poll_char(void);

/* Framebuffer access for the future graphics subsystem / desktop */
void *console_fb_base(void);
u32   console_fb_width(void);
u32   console_fb_height(void);
u32   console_fb_pitch(void);
u32   console_fb_format(void);
void  console_set_graphics(int on);

#endif
