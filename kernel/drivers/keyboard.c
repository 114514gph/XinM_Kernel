/*
 * XinM_Kernel - PS/2 keyboard (IRQ1)
 */
#include "keyboard.h"
#include "io.h"
#include "console.h"
#include "kprintf.h"
#ifdef XINM_DESKTOP
#include "desktop.h"
extern int g_desktop_active;
#endif

static int shift;
static int ctrl;
static int caps;
static int alt;

static const char map_lower[128] = {
    0, 27, '1','2','3','4','5','6','7','8','9','0','-','=', '\b',
    '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
    0, 'a','s','d','f','g','h','j','k','l',';','\'','`',
    0, '\\','z','x','c','v','b','n','m',',','.','/',
    0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    '7','8','9','-','4','5','6','+','1','2','3','0','.',
};

static const char map_upper[128] = {
    0, 27, '!','@','#','$','%','^','&','*','(',')','_','+', '\b',
    '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
    0, 'A','S','D','F','G','H','J','K','L',':','"','~',
    0, '|','Z','X','C','V','B','N','M','<','>','?',
    0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    '7','8','9','-','4','5','6','+','1','2','3','0','.',
};

void keyboard_irq(void)
{
    u8 sc = inb(0x60);
    if (sc & 0x80) { /* key release */
        u8 code = sc & 0x7F;
        if (code == 0x2A || code == 0x36) shift = 0;
        if (code == 0x1D) ctrl = 0;
        if (code == 0x38) alt = 0;
        return;
    }

    if (sc == 0x2A || sc == 0x36) { shift = 1; return; }
    if (sc == 0x1D) { ctrl = 1; return; }
    if (sc == 0x38) { alt = 1; return; }
    if (sc == 0x3A) { caps = !caps; return; }

    char c;
    if (shift) c = map_upper[sc];
    else c = map_lower[sc];
    if (caps && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (caps && c >= 'A' && c <= 'Z' && shift) c = (char)(c - 'A' + 'a');
    if (ctrl && (c == 'l' || c == 'L')) { console_clear(); return; }
    if (ctrl && (c == 'c' || c == 'C')) { console_input_feed(3); return; }
#ifdef XINM_DESKTOP
    if (g_desktop_active) { if (c) desktop_input_char(c); return; }
#endif
    if (c) console_input_feed(c);
}

void keyboard_init(void)
{
    /* drain output buffer */
    while (inb(0x64) & 1) (void)inb(0x60);
}
