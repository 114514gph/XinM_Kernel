/* PS/2 mouse (IRQ12) for XinM_Desktop pointer input. */
#include "mouse.h"
#include "io.h"
#ifdef XINM_DESKTOP
#include "desktop.h"
#endif

static u8 packet[3];
static int cycle;
static int last_buttons;
static int dx, dy;

static void wait_write(void) { for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) ; }
static void wait_read(void) { for (int i = 0; i < 100000 && !(inb(0x64) & 1); i++) ; }
static void wr(u8 v) { wait_write(); outb(0x60, v); }
static u8 rd(void) { wait_read(); return inb(0x60); }
static void cmd(u8 v) { wait_write(); outb(0x64, v); }

void mouse_init(void)
{
    cmd(0xA8);                 /* enable auxiliary port */
    cmd(0x20); u8 cfg = rd();
    cfg |= 0x02;               /* IRQ12 */
    cfg &= (u8)~0x20;          /* enable clock */
    cmd(0x60); wr(cfg);
    cmd(0xD4); wr(0xF6); rd();  /* defaults */
    cmd(0xD4); wr(0xF4); rd();  /* enable reporting */
    cycle = 0; last_buttons = 0; dx = dy = 0;
}

void mouse_irq(void)
{
    u8 st = inb(0x64);
    if (!(st & 0x20)) return;
    u8 b = inb(0x60);
    if (cycle == 0 && !(b & 0x08)) return;
    packet[cycle++] = b;
    if (cycle < 3) return;
    cycle = 0;
    int buttons = packet[0] & 7;
    int ddx = (int)(signed char)packet[1];
    int ddy = (int)(signed char)packet[2];
    if (packet[0] & 0xC0) return; /* overflow */
    dx += ddx; dy += ddy;
#ifdef XINM_DESKTOP
    if (buttons != last_buttons || ddx || ddy)
        desktop_mouse_update(ddx, ddy, buttons);
#else
    (void)buttons;
#endif
    last_buttons = buttons;
}
