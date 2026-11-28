/*
 * XinM_Kernel - 16550 UART driver (x86 COM ports)
 */
#include "uart.h"
#include "io.h"
#include "arch.h"
#include "boot.h"

static u16 g_port;
static int g_present;
#if defined(__aarch64__)
static volatile u32 *g_pl011;
#define PL011_DR   0x00
#define PL011_FR   0x18
#define PL011_IBRD 0x24
#define PL011_FBRD 0x28
#define PL011_LCRH 0x2C
#define PL011_CR   0x30
#define PL011_ICR  0x44
#endif

void uart_init(u64 base, u32 type)
{
#if defined(__aarch64__)
    if (type == 2 && base) {
        g_pl011 = (volatile u32 *)(uintptr_t)phys_to_virt(base);
        g_present = 1;
        g_pl011[PL011_CR / 4] = 0;
        g_pl011[PL011_ICR / 4] = 0x7FF;
        g_pl011[PL011_IBRD / 4] = 13;      /* 115200 @ 24 MHz */
        g_pl011[PL011_FBRD / 4] = 1;
        g_pl011[PL011_LCRH / 4] = 0x70;    /* 8N1, FIFOs */
        g_pl011[PL011_CR / 4] = 0x301;     /* UARTEN|TXE|RXE */
        return;
    }
#endif
    if (type != 1) { g_present = 0; return; }
    g_port = (u16)base;
    g_present = 1;
    outb(g_port + 1, 0x00);   /* disable interrupts */
    outb(g_port + 3, 0x80);   /* DLAB */
    outb(g_port + 0, 0x01);   /* divisor 1 = 115200 baud */
    outb(g_port + 1, 0x00);
    outb(g_port + 3, 0x03);   /* 8N1 */
    outb(g_port + 2, 0xC7);   /* FIFO enable, clear, 14-byte trigger */
    outb(g_port + 4, 0x0B);   /* IRQs enabled, RTS/DSR */
}

void uart_putc(char c)
{
    if (!g_present) return;
#if defined(__aarch64__)
    if (g_pl011) {
        while (g_pl011[PL011_FR / 4] & (1u << 5)) { }
        g_pl011[PL011_DR / 4] = (u32)(u8)c;
        return;
    }
#endif
    while (!(inb(g_port + 5) & 0x20)) { }
    outb(g_port, (u8)c);
}

int uart_rx_ready(void)
{
    if (!g_present) return 0;
#if defined(__aarch64__)
    if (g_pl011)
        return !(g_pl011[PL011_FR / 4] & (1u << 4)) &&
               !(g_pl011[PL011_FR / 4] & (1u << 6));
#endif
    return (inb(g_port + 5) & 0x01) != 0;
}

int uart_poll_char(void)
{
#if defined(__aarch64__)
    if (g_pl011 && uart_rx_ready())
        return (int)(g_pl011[PL011_DR / 4] & 0xFF);
#endif
    if (g_present && (inb(g_port + 5) & 0x01))
        return (int)inb(g_port);
    (void)g_port;
    return -1;
}

char uart_getc(void)
{
    while (!uart_rx_ready()) { }
#if defined(__aarch64__)
    if (g_pl011) return (char)(g_pl011[PL011_DR / 4] & 0xFF);
#endif
    return (char)inb(g_port);
}

void uart_irq_enable(void)
{
    if (g_present) outb(g_port + 1, 0x01);
}

void uart_irq_handler(void)
{
    if (!g_present) return;
    while (inb(g_port + 5) & 0x01) {
        char c = (char)inb(g_port);
        extern void console_input_feed(char ch);
        console_input_feed(c);
    }
}
