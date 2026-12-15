#include "emu_uart.h"
#include <stddef.h>

/* Freestanding compiler-support primitives required by GCC under -nostdlib. */
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;
    for (i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; ++i) {
        d[i] = (uint8_t)c;
    }
    return dst;
}

/*
 * Emulator-only UDMA UART0 helper matching tools/emu/baochip_emu.py.
 * Stages TX bytes in IFRAM0 (0x50000000) and triggers UDMA UART0 TX DMA.
 * Not part of core portable C99 runtime.
 */
#define EMU_IFRAM0_TX_BUF   ((volatile uint8_t *)0x50000000U)
#define EMU_UART0_TX_SADDR  (*(volatile uint32_t *)0x50101010U)
#define EMU_UART0_TX_SIZE   (*(volatile uint32_t *)0x50101014U)
#define EMU_UART0_TX_CFG    (*(volatile uint32_t *)0x50101018U)
#define EMU_UDMA_CFG_EN     UINT32_C(0x10)

void emu_uart_puts(const char *s) {
    uint32_t n = 0U;
    if (s == (const char *)0) {
        return;
    }
    while (s[n] != '\0') {
        EMU_IFRAM0_TX_BUF[n & 255U] = (uint8_t)s[n];
        n += 1U;
        if ((n & 255U) == 0U || s[n] == '\0') {
            uint32_t chunk = (n & 255U) == 0U ? 256U : (n & 255U);
            EMU_UART0_TX_SADDR = UINT32_C(0x50000000);
            EMU_UART0_TX_SIZE = chunk;
            EMU_UART0_TX_CFG = EMU_UDMA_CFG_EN;
        }
    }
}

void emu_uart_put_u32(uint32_t v) {
    char buf[12];
    int idx = 11;
    buf[idx] = '\0';
    if (v == 0U) {
        idx -= 1;
        buf[idx] = '0';
    } else {
        while (v > 0U && idx > 0) {
            idx -= 1;
            buf[idx] = (char)('0' + (v % 10U));
            v /= 10U;
        }
    }
    emu_uart_puts(&buf[idx]);
}

void emu_uart_put_hex32(uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    int i;
    buf[0] = '0';
    buf[1] = 'x';
    for (i = 0; i < 8; ++i) {
        buf[2 + i] = hex[(v >> (uint32_t)((7 - i) * 4)) & 0xFU];
    }
    buf[10] = '\0';
    emu_uart_puts(buf);
}

void emu_uart_put_hex64(uint64_t v) {
    emu_uart_put_hex32((uint32_t)(v >> 32U));
    emu_uart_put_hex32((uint32_t)(v & UINT32_C(0xFFFFFFFF))) ;
}
