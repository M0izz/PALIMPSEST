#ifndef PALIMPSEST_PAL_CHECKPOINT_H
#define PALIMPSEST_PAL_CHECKPOINT_H

#include "pal_hal.h"
#include "pal_simulation.h"

/*
 * Phase V: Crash-Consistent 32B-Page Dual-Slot Persistence & Recovery
 *
 * Geometry inside non-volatile region (e.g., Baochip-1x RRAM_USER_BASE):
 *   Slot 0: [slot0_offset .. slot0_offset + slot_stride - 1]
 *   Slot 1: [slot0_offset + slot_stride .. slot0_offset + 2 * slot_stride - 1]
 *
 * Within each slot (32-byte aligned throughout):
 *   +0 .. +31                   : 32B Header page (magic, version, commit_seq, payload_len, payload_crc32, tick, header_crc32)
 *   +32 .. +32+ceil32(len)-1    : 32B-aligned streamed checkpoint payload
 *   +(slot_stride - 32) .. end  : 32B Commit Footer page (written ONLY last after all payload pages succeed)
 */

#define PAL_CKPT_MAGIC          UINT32_C(0x50414C43) /* "PALC" */
#define PAL_CKPT_FOOTER_MAGIC   UINT32_C(0x434F4D54) /* "COMT" */
#define PAL_CKPT_VERSION        UINT16_C(1)
#define PAL_CKPT_MIN_SLOT_BYTES UINT32_C(131072)     /* 128 KiB covers worst-case 64 orgs + 2048 lineage */
#define PAL_CKPT_MAX_PAYLOAD    (PAL_CKPT_MIN_SLOT_BYTES - (2U * PAL_HAL_NV_PAGE_SIZE))

typedef struct {
    uint32_t region_offset;
    uint32_t slot_stride_bytes; /* Must be multiple of 32 and >= PAL_CKPT_MIN_SLOT_BYTES */
} pal_checkpoint_layout_t;

typedef struct {
    uint8_t  valid;
    uint8_t  _pad[3];
    uint32_t slot_index;
    uint64_t commit_seq;
    uint32_t tick;
    uint32_t payload_len;
    uint32_t payload_crc32;
} pal_checkpoint_slot_info_t;

typedef struct {
    uint32_t slot_used;
    uint64_t commit_seq;
    uint32_t bytes_written;
    uint32_t pages_written;
} pal_checkpoint_save_result_t;

void pal_checkpoint_layout_default(pal_checkpoint_layout_t *layout);
pal_status_t pal_checkpoint_layout_validate(const pal_checkpoint_layout_t *layout);

/* Measure serialized payload byte count and total 32B pages required (including footer/header). */
pal_status_t pal_checkpoint_measure(
    const pal_sim_t *sim,
    uint32_t *out_payload_bytes,
    uint32_t *out_total_pages
);

/* Inspect both dual slots without modifying any simulation state or NV storage. */
pal_status_t pal_checkpoint_probe(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    pal_checkpoint_slot_info_t out_slots[2],
    int32_t *out_best_slot_idx
);

/*
 * Save committed simulation state using streaming 32-byte pages into the inactive/older slot:
 *   1. Invalidate inactive slot commit footer (1 page write of 0xFF)
 *   2. Write header page
 *   3. Stream payload in exact 32-byte pages (no large RAM staging copy)
 *   4. Write atomic 32-byte commit footer last
 */
pal_status_t pal_checkpoint_save(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    const pal_sim_t *sim,
    pal_checkpoint_save_result_t *out_result
);

/*
 * Recover the highest valid committed checkpoint into `out_sim`.
 * Never modifies `out_sim` unless a full header + payload CRC32 + commit footer check passes.
 */
pal_status_t pal_checkpoint_recover(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    pal_sim_t *out_sim,
    pal_checkpoint_slot_info_t *out_loaded_info
);

#endif /* PALIMPSEST_PAL_CHECKPOINT_H */
