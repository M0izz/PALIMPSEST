#ifndef PALIMPSEST_PAL_HAL_H
#define PALIMPSEST_PAL_HAL_H

#include "pal_types.h"

/*
 * Platform Hardware Abstraction Layer (PALIMPSEST Phase IV)
 *
 * Separates the hardware-independent PALIMPSEST simulation engine from:
 *   - monotonic time & watchdog service
 *   - hardware/mock entropy source
 *   - page-oriented non-volatile persistence (e.g. Baochip-1x 32B ReRAM pages)
 *   - bounded SRAM/budget telemetry
 *   - observer diagnostics / frame transport
 *
 * Rule: No silent fallback masquerading as working hardware. Unimplemented or
 * unavailable interfaces MUST return PAL_ERR_UNSUPPORTED, PAL_ERR_TIMEOUT, or PAL_ERR_IO.
 */

#define PAL_HAL_NV_PAGE_SIZE 32U

typedef struct {
    uint32_t sram_total_bytes;
    uint32_t sram_runtime_bytes;
    uint32_t sram_stack_reserved_bytes;
    uint32_t nv_region_bytes;
    uint32_t nv_page_size_bytes;
} pal_hal_mem_info_t;

typedef struct {
    const char *platform_name;
    uint32_t    capabilities_mask;

    pal_status_t (*init_fn)(void *ctx);
    void (*deinit_fn)(void *ctx);

    pal_status_t (*millis_fn)(void *ctx, uint64_t *out_ms);
    pal_status_t (*wdt_feed_fn)(void *ctx);

    pal_status_t (*entropy_words_fn)(void *ctx, uint32_t *out_words, size_t word_count);

    pal_status_t (*nv_read_fn)(void *ctx, uint32_t offset, uint8_t *out_buf, size_t len);
    pal_status_t (*nv_write_page_fn)(void *ctx, uint32_t offset, const uint8_t page_data[PAL_HAL_NV_PAGE_SIZE]);

    pal_status_t (*mem_info_fn)(void *ctx, pal_hal_mem_info_t *out_info);
    pal_status_t (*diag_write_fn)(void *ctx, const uint8_t *data, size_t len, size_t *out_written);

    void *ctx;
} pal_hal_t;

#define PAL_HAL_CAP_TIME      (UINT32_C(1) << 0)
#define PAL_HAL_CAP_WDT       (UINT32_C(1) << 1)
#define PAL_HAL_CAP_ENTROPY   (UINT32_C(1) << 2)
#define PAL_HAL_CAP_NV        (UINT32_C(1) << 3)
#define PAL_HAL_CAP_MEM_INFO  (UINT32_C(1) << 4)
#define PAL_HAL_CAP_DIAG      (UINT32_C(1) << 5)

/* Deterministic host / RV32 emulator test adapter (with fault-injection hooks) */
typedef struct {
    uint8_t  *nv_storage;
    uint32_t  nv_size;
    uint64_t  monotonic_ms;
    uint64_t  entropy_counter;
    uint32_t  entropy_seed;
    uint32_t  fail_nv_write_on_call;    /* 0 = disabled; N >= 1 fails on Nth page write */
    uint32_t  nv_write_calls;
    uint32_t  nv_read_calls;
    uint32_t  wdt_feeds;
    uint8_t   initialized;
    uint8_t   entropy_available;
    uint8_t   nv_available;
    uint8_t   force_entropy_timeout;
    uint8_t   force_entropy_stuck_zero; /* fault-injection: all-zero stuck TRNG output */
    uint8_t   _pad[3];
    uint8_t  *diag_buf;
    size_t    diag_cap;
    size_t    diag_len;
} pal_hal_test_ctx_t;

pal_status_t pal_hal_init(const pal_hal_t *hal);
void pal_hal_deinit(const pal_hal_t *hal);
pal_status_t pal_hal_millis(const pal_hal_t *hal, uint64_t *out_ms);
pal_status_t pal_hal_wdt_feed(const pal_hal_t *hal);
pal_status_t pal_hal_get_entropy(const pal_hal_t *hal, uint32_t *out_words, size_t word_count);
pal_status_t pal_hal_nv_read(const pal_hal_t *hal, uint32_t offset, uint8_t *out_buf, size_t len);
pal_status_t pal_hal_nv_write_page(const pal_hal_t *hal, uint32_t offset, const uint8_t page_data[PAL_HAL_NV_PAGE_SIZE]);
pal_status_t pal_hal_mem_info(const pal_hal_t *hal, pal_hal_mem_info_t *out_info);
pal_status_t pal_hal_diag_write(const pal_hal_t *hal, const uint8_t *data, size_t len, size_t *out_written);

/* Deterministic test/emulator adapter setup */
pal_status_t pal_hal_test_init(
    pal_hal_t *out_hal,
    pal_hal_test_ctx_t *ctx,
    uint8_t *nv_backing,
    uint32_t nv_size,
    uint8_t *diag_backing,
    size_t diag_cap
);

/* Compute standard CRC32 (IEEE 802.3 polynomial 0xEDB88320) incrementally */
uint32_t pal_crc32_update(uint32_t crc_in, const uint8_t *data, size_t len);

#endif /* PALIMPSEST_PAL_HAL_H */
