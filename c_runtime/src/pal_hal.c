#include "palimpsest/pal_hal.h"

pal_status_t pal_hal_init(const pal_hal_t *hal) {
    if (hal == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (hal->init_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->init_fn(hal->ctx);
}

void pal_hal_deinit(const pal_hal_t *hal) {
    if (hal != NULL && hal->deinit_fn != NULL) {
        hal->deinit_fn(hal->ctx);
    }
}

pal_status_t pal_hal_millis(const pal_hal_t *hal, uint64_t *out_ms) {
    if (hal == NULL || out_ms == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (hal->millis_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->millis_fn(hal->ctx, out_ms);
}

pal_status_t pal_hal_wdt_feed(const pal_hal_t *hal) {
    if (hal == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (hal->wdt_feed_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->wdt_feed_fn(hal->ctx);
}

pal_status_t pal_hal_get_entropy(const pal_hal_t *hal, uint32_t *out_words, size_t word_count) {
    if (hal == NULL || (word_count > 0U && out_words == NULL)) {
        return PAL_ERR_NULL_ARG;
    }
    if (word_count == 0U) {
        return PAL_OK;
    }
    if (hal->entropy_words_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->entropy_words_fn(hal->ctx, out_words, word_count);
}

pal_status_t pal_hal_nv_read(const pal_hal_t *hal, uint32_t offset, uint8_t *out_buf, size_t len) {
    if (hal == NULL || (len > 0U && out_buf == NULL)) {
        return PAL_ERR_NULL_ARG;
    }
    if (len == 0U) {
        return PAL_OK;
    }
    if (hal->nv_read_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->nv_read_fn(hal->ctx, offset, out_buf, len);
}

pal_status_t pal_hal_nv_write_page(const pal_hal_t *hal, uint32_t offset, const uint8_t page_data[PAL_HAL_NV_PAGE_SIZE]) {
    if (hal == NULL || page_data == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if ((offset & (PAL_HAL_NV_PAGE_SIZE - 1U)) != 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (hal->nv_write_page_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->nv_write_page_fn(hal->ctx, offset, page_data);
}

pal_status_t pal_hal_mem_info(const pal_hal_t *hal, pal_hal_mem_info_t *out_info) {
    if (hal == NULL || out_info == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (hal->mem_info_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->mem_info_fn(hal->ctx, out_info);
}

pal_status_t pal_hal_diag_write(const pal_hal_t *hal, const uint8_t *data, size_t len, size_t *out_written) {
    if (hal == NULL || (len > 0U && data == NULL)) {
        return PAL_ERR_NULL_ARG;
    }
    if (hal->diag_write_fn == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    return hal->diag_write_fn(hal->ctx, data, len, out_written);
}

static pal_status_t test_init(void *raw) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    if (c == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    c->initialized = 1U;
    return PAL_OK;
}

static void test_deinit(void *raw) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    if (c != NULL) {
        c->initialized = 0U;
    }
}

static pal_status_t test_millis(void *raw, uint64_t *out_ms) {
    const pal_hal_test_ctx_t *c = (const pal_hal_test_ctx_t *)raw;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    *out_ms = c->monotonic_ms;
    return PAL_OK;
}

static pal_status_t test_wdt_feed(void *raw) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    c->wdt_feeds += 1U;
    return PAL_OK;
}

static pal_status_t test_entropy_words(void *raw, uint32_t *out_words, size_t word_count) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    size_t i;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (c->entropy_available == 0U) {
        return PAL_ERR_UNSUPPORTED;
    }
    if (c->force_entropy_timeout != 0U) {
        return PAL_ERR_TIMEOUT;
    }
    for (i = 0U; i < word_count; ++i) {
        if (c->force_entropy_stuck_zero != 0U) {
            out_words[i] = 0U;
        } else {
            /* Deterministic SplitMix-style synthetic word stream for host/emu testing */
            uint64_t z;
            c->entropy_counter += UINT64_C(0x9E3779B97F4A7C15);
            z = c->entropy_counter ^ ((uint64_t)c->entropy_seed << 32);
            z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
            z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
            out_words[i] = (uint32_t)(z ^ (z >> 31));
        }
    }
    return PAL_OK;
}

static pal_status_t test_nv_read(void *raw, uint32_t offset, uint8_t *out_buf, size_t len) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    size_t i;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (c->nv_available == 0U || c->nv_storage == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    if (len > (size_t)c->nv_size || (size_t)offset > (size_t)c->nv_size - len) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    for (i = 0U; i < len; ++i) {
        out_buf[i] = c->nv_storage[(size_t)offset + i];
    }
    c->nv_read_calls += 1U;
    return PAL_OK;
}

static pal_status_t test_nv_write_page(void *raw, uint32_t offset, const uint8_t page_data[PAL_HAL_NV_PAGE_SIZE]) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    size_t i;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (c->nv_available == 0U || c->nv_storage == NULL) {
        return PAL_ERR_UNSUPPORTED;
    }
    if (offset > c->nv_size || (c->nv_size - offset) < PAL_HAL_NV_PAGE_SIZE) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if ((offset & (PAL_HAL_NV_PAGE_SIZE - 1U)) != 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    c->nv_write_calls += 1U;
    if (c->fail_nv_write_on_call != 0U && c->nv_write_calls == c->fail_nv_write_on_call) {
        /* Simulate partial 16-byte page write before power loss/IO abort */
        for (i = 0U; i < PAL_HAL_NV_PAGE_SIZE / 2U; ++i) {
            c->nv_storage[(size_t)offset + i] = page_data[i];
        }
        return PAL_ERR_IO;
    }
    for (i = 0U; i < PAL_HAL_NV_PAGE_SIZE; ++i) {
        c->nv_storage[(size_t)offset + i] = page_data[i];
    }
    return PAL_OK;
}

static pal_status_t test_mem_info(void *raw, pal_hal_mem_info_t *out_info) {
    const pal_hal_test_ctx_t *c = (const pal_hal_test_ctx_t *)raw;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    out_info->sram_total_bytes = UINT32_C(2097152);
    out_info->sram_runtime_bytes = UINT32_C(136576);
    out_info->sram_stack_reserved_bytes = UINT32_C(8192);
    out_info->nv_region_bytes = c->nv_size;
    out_info->nv_page_size_bytes = PAL_HAL_NV_PAGE_SIZE;
    return PAL_OK;
}

static pal_status_t test_diag_write(void *raw, const uint8_t *data, size_t len, size_t *out_written) {
    pal_hal_test_ctx_t *c = (pal_hal_test_ctx_t *)raw;
    size_t i;
    size_t rem;
    size_t n;
    if (c == NULL || c->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (c->diag_buf == NULL || c->diag_cap == 0U) {
        return PAL_ERR_UNSUPPORTED;
    }
    rem = (c->diag_len < c->diag_cap) ? (c->diag_cap - c->diag_len) : 0U;
    n = (len < rem) ? len : rem;
    for (i = 0U; i < n; ++i) {
        c->diag_buf[c->diag_len + i] = data[i];
    }
    c->diag_len += n;
    if (out_written != NULL) {
        *out_written = n;
    }
    return (n == len) ? PAL_OK : PAL_ERR_CAPACITY;
}

pal_status_t pal_hal_test_init(
    pal_hal_t *out_hal,
    pal_hal_test_ctx_t *ctx,
    uint8_t *nv_backing,
    uint32_t nv_size,
    uint8_t *diag_backing,
    size_t diag_cap
) {
    size_t i;
    if (out_hal == NULL || ctx == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (nv_backing != NULL && (nv_size & (PAL_HAL_NV_PAGE_SIZE - 1U)) != 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    ctx->nv_storage = nv_backing;
    ctx->nv_size = nv_size;
    ctx->monotonic_ms = 0U;
    ctx->entropy_counter = 0U;
    ctx->entropy_seed = UINT32_C(0x5A17BEEF);
    ctx->fail_nv_write_on_call = 0U;
    ctx->nv_write_calls = 0U;
    ctx->nv_read_calls = 0U;
    ctx->wdt_feeds = 0U;
    ctx->initialized = 0U;
    ctx->entropy_available = 1U;
    ctx->nv_available = (nv_backing != NULL && nv_size > 0U) ? 1U : 0U;
    ctx->force_entropy_timeout = 0U;
    ctx->force_entropy_stuck_zero = 0U;
    ctx->_pad[0] = 0U;
    ctx->_pad[1] = 0U;
    ctx->_pad[2] = 0U;
    ctx->diag_buf = diag_backing;
    ctx->diag_cap = diag_cap;
    ctx->diag_len = 0U;

    if (nv_backing != NULL) {
        for (i = 0U; i < (size_t)nv_size; ++i) {
            nv_backing[i] = 0xFFU; /* Erased ReRAM default state */
        }
    }

    out_hal->platform_name = "host_or_emu_test";
    out_hal->capabilities_mask = PAL_HAL_CAP_TIME | PAL_HAL_CAP_WDT | PAL_HAL_CAP_ENTROPY |
                                 PAL_HAL_CAP_NV | PAL_HAL_CAP_MEM_INFO | PAL_HAL_CAP_DIAG;
    out_hal->init_fn = test_init;
    out_hal->deinit_fn = test_deinit;
    out_hal->millis_fn = test_millis;
    out_hal->wdt_feed_fn = test_wdt_feed;
    out_hal->entropy_words_fn = test_entropy_words;
    out_hal->nv_read_fn = test_nv_read;
    out_hal->nv_write_page_fn = test_nv_write_page;
    out_hal->mem_info_fn = test_mem_info;
    out_hal->diag_write_fn = test_diag_write;
    out_hal->ctx = ctx;
    return PAL_OK;
}

uint32_t pal_crc32_update(uint32_t crc_in, const uint8_t *data, size_t len) {
    uint32_t crc = ~crc_in;
    size_t i;
    if (data == NULL) {
        return crc_in;
    }
    for (i = 0U; i < len; ++i) {
        uint8_t b = data[i];
        uint32_t bit;
        crc ^= (uint32_t)b;
        for (bit = 0U; bit < 8U; ++bit) {
            uint32_t mask = (crc & 1U) ? UINT32_C(0xEDB88320) : UINT32_C(0);
            crc = (crc >> 1U) ^ mask;
        }
    }
    return ~crc;
}
