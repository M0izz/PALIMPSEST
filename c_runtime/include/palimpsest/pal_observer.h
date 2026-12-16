#ifndef PALIMPSEST_PAL_OBSERVER_H
#define PALIMPSEST_PAL_OBSERVER_H

#include "pal_hal.h"
#include "pal_simulation.h"

/*
 * Phase VIII: Transport-Independent Observer Binary Frame Codec
 *
 * Frame layout (little-endian, UART/USB CDC/FIFO transport agnostic):
 *   [0..1]   SYNC      = 0x50, 0x4C ("PL")
 *   [2]      VERSION   = 1
 *   [3]      MSG_TYPE  = pal_obs_msg_type_t
 *   [4..5]   SEQ       = uint16_t
 *   [6..7]   PAY_LEN   = uint16_t (<= PAL_OBS_MAX_PAYLOAD)
 *   [8..N-5] PAYLOAD
 *   [N-4..N-1] CRC32 (IEEE 802.3 over bytes [0 .. N-5])
 */

#define PAL_OBS_SYNC0       UINT8_C(0x50)
#define PAL_OBS_SYNC1       UINT8_C(0x4C)
#define PAL_OBS_PROTO_VER   UINT8_C(1)
#define PAL_OBS_HEADER_SIZE 8U
#define PAL_OBS_CRC_SIZE    4U
#define PAL_OBS_MAX_PAYLOAD 128U
#define PAL_OBS_MAX_FRAME   (PAL_OBS_HEADER_SIZE + PAL_OBS_MAX_PAYLOAD + PAL_OBS_CRC_SIZE)

typedef enum {
    PAL_OBS_MSG_STATUS_SNAPSHOT = 0x01,
    PAL_OBS_MSG_TICK_SUMMARY    = 0x02,
    PAL_OBS_MSG_CHECKPOINT_EVENT = 0x03,
    PAL_OBS_MSG_CMD_SET_RUNSTATE = 0x10
} pal_obs_msg_type_t;

pal_status_t pal_obs_encode_frame(
    uint8_t msg_type,
    uint16_t seq,
    const uint8_t *payload,
    uint16_t payload_len,
    uint8_t *out_frame,
    size_t out_cap,
    size_t *out_frame_len
);

pal_status_t pal_obs_decode_frame(
    const uint8_t *frame,
    size_t frame_len,
    uint8_t *out_msg_type,
    uint16_t *out_seq,
    uint8_t *out_payload,
    size_t out_payload_cap,
    uint16_t *out_payload_len
);

/* Build and transmit compact 32-byte tick summary telemetry frame via HAL diag_write */
pal_status_t pal_obs_emit_tick_telemetry(
    const pal_hal_t *hal,
    uint16_t seq,
    const pal_sim_t *sim,
    const pal_tick_metrics_t *tm,
    size_t *out_bytes_sent
);

#endif /* PALIMPSEST_PAL_OBSERVER_H */
