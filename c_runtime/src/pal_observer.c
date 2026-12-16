#include "palimpsest/pal_observer.h"

static void obs_put16(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static uint16_t obs_get16(const uint8_t *src) {
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static void obs_put32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t obs_get32(const uint8_t *src) {
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) | ((uint32_t)src[3] << 24U);
}

static void obs_put64(uint8_t *dst, uint64_t v) {
    obs_put32(dst, (uint32_t)(v & UINT64_C(0xFFFFFFFF)));
    obs_put32(dst + 4U, (uint32_t)(v >> 32U));
}

pal_status_t pal_obs_encode_frame(
    uint8_t msg_type,
    uint16_t seq,
    const uint8_t *payload,
    uint16_t payload_len,
    uint8_t *out_frame,
    size_t out_cap,
    size_t *out_frame_len
) {
    size_t total;
    uint32_t crc;
    size_t i;

    if (out_frame == NULL || out_frame_len == NULL || (payload_len > 0U && payload == NULL)) {
        return PAL_ERR_NULL_ARG;
    }
    if (payload_len > PAL_OBS_MAX_PAYLOAD) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    total = (size_t)PAL_OBS_HEADER_SIZE + (size_t)payload_len + (size_t)PAL_OBS_CRC_SIZE;
    if (out_cap < total) {
        return PAL_ERR_CAPACITY;
    }

    out_frame[0] = PAL_OBS_SYNC0;
    out_frame[1] = PAL_OBS_SYNC1;
    out_frame[2] = PAL_OBS_PROTO_VER;
    out_frame[3] = msg_type;
    obs_put16(out_frame + 4U, seq);
    obs_put16(out_frame + 6U, payload_len);
    for (i = 0U; i < (size_t)payload_len; ++i) {
        out_frame[PAL_OBS_HEADER_SIZE + i] = payload[i];
    }

    crc = pal_crc32_update(0U, out_frame, (size_t)PAL_OBS_HEADER_SIZE + (size_t)payload_len);
    obs_put32(out_frame + PAL_OBS_HEADER_SIZE + payload_len, crc);
    *out_frame_len = total;
    return PAL_OK;
}

pal_status_t pal_obs_decode_frame(
    const uint8_t *frame,
    size_t frame_len,
    uint8_t *out_msg_type,
    uint16_t *out_seq,
    uint8_t *out_payload,
    size_t out_payload_cap,
    uint16_t *out_payload_len
) {
    uint16_t plen;
    uint32_t expected_crc;
    uint32_t got_crc;
    size_t i;

    if (frame == NULL || out_msg_type == NULL || out_seq == NULL || out_payload_len == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (frame_len < (size_t)(PAL_OBS_HEADER_SIZE + PAL_OBS_CRC_SIZE)) {
        return PAL_ERR_CORRUPT;
    }
    if (frame[0] != PAL_OBS_SYNC0 || frame[1] != PAL_OBS_SYNC1 || frame[2] != PAL_OBS_PROTO_VER) {
        return PAL_ERR_CORRUPT;
    }
    plen = obs_get16(frame + 6U);
    if (plen > PAL_OBS_MAX_PAYLOAD ||
        frame_len != ((size_t)PAL_OBS_HEADER_SIZE + (size_t)plen + (size_t)PAL_OBS_CRC_SIZE)) {
        return PAL_ERR_CORRUPT;
    }
    expected_crc = pal_crc32_update(0U, frame, (size_t)PAL_OBS_HEADER_SIZE + (size_t)plen);
    got_crc = obs_get32(frame + PAL_OBS_HEADER_SIZE + plen);
    if (expected_crc != got_crc) {
        return PAL_ERR_CORRUPT;
    }
    if (plen > 0U && out_payload == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (out_payload_cap < (size_t)plen) {
        return PAL_ERR_CAPACITY;
    }

    *out_msg_type = frame[3];
    *out_seq = obs_get16(frame + 4U);
    *out_payload_len = plen;
    for (i = 0U; i < (size_t)plen; ++i) {
        out_payload[i] = frame[PAL_OBS_HEADER_SIZE + i];
    }
    return PAL_OK;
}

pal_status_t pal_obs_emit_tick_telemetry(
    const pal_hal_t *hal,
    uint16_t seq,
    const pal_sim_t *sim,
    const pal_tick_metrics_t *tm,
    size_t *out_bytes_sent
) {
    uint8_t payload[48];
    uint8_t frame[PAL_OBS_MAX_FRAME];
    size_t flen = 0U;
    pal_status_t st;

    if (hal == NULL || sim == NULL || tm == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    obs_put32(payload + 0U, tm->tick);
    obs_put32(payload + 4U, tm->population);
    obs_put32(payload + 8U, tm->births);
    obs_put32(payload + 12U, tm->deaths);
    obs_put32(payload + 16U, tm->unique_genomes);
    obs_put32(payload + 20U, tm->max_lineage_depth);
    obs_put32(payload + 24U, tm->memory_used_bytes);
    obs_put32(payload + 28U, tm->peak_memory_used_bytes_tick);
    obs_put32(payload + 32U, tm->execution_budget_throttles_tick);
    obs_put32(payload + 36U, (uint32_t)(tm->total_env_resources & UINT64_C(0xFFFFFFFF)));
    obs_put64(payload + 40U, sim->rng.state);

    st = pal_obs_encode_frame(
        (uint8_t)PAL_OBS_MSG_TICK_SUMMARY,
        seq,
        payload,
        48U,
        frame,
        sizeof(frame),
        &flen
    );
    if (st != PAL_OK) {
        return st;
    }
    return pal_hal_diag_write(hal, frame, flen, out_bytes_sent);
}
