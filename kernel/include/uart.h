/*
 * XinM_Kernel - UART abstraction
 */
#ifndef XINM_UART_H
#define XINM_UART_H

#include "types.h"

void uart_init(u64 base, u32 type);
void uart_putc(char c);
int  uart_rx_ready(void);
int  uart_poll_char(void);
char uart_getc(void);
void uart_irq_enable(void);
void uart_irq_handler(void);

#endif
