#ifndef PALIMPSEST_EMU_UART_H
#define PALIMPSEST_EMU_UART_H

#include <stdint.h>

void emu_uart_puts(const char *s);
void emu_uart_put_u32(uint32_t v);
void emu_uart_put_hex32(uint32_t v);
void emu_uart_put_hex64(uint64_t v);

#endif /* PALIMPSEST_EMU_UART_H */
