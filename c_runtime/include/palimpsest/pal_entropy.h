#ifndef PALIMPSEST_PAL_ENTROPY_H
#define PALIMPSEST_PAL_ENTROPY_H

#include "pal_hal.h"
#include "pal_prng.h"

/*
 * Phase VI Hardware-Seeded & Deterministic Entropy Manager
 *
 * Strictly separates reproducible PCG32 research experiments from non-deterministic
 * TRNG initialization and explicit hardware unavailability handling.
 */

typedef enum {
    PAL_ENTROPY_MODE_DETERMINISTIC = 0,          /* Uses caller fixed seed; hardware untouched */
    PAL_ENTROPY_MODE_HARDWARE_SEEDED = 1,        /* Requires HAL entropy + health check -> seeds PCG32 */
    PAL_ENTROPY_MODE_AUTHORIZED_FALLBACK = 2     /* Tries HAL entropy; on failure uses documented fallback_seed and flags it */
} pal_entropy_mode_t;

typedef struct {
    uint64_t           resolved_seed;
    uint32_t           raw_words[2];
    pal_entropy_mode_t mode_used;
    pal_status_t       hw_status;
    uint8_t            used_hardware_entropy;
    uint8_t            used_authorized_fallback;
    uint8_t            _pad[2];
} pal_entropy_seed_report_t;

/*
 * Acquire a 64-bit PCG32 root seed according to `mode`, initialize `out_rng` if non-NULL,
 * and populate `out_report`. Rejects degenerate/stuck all-zero or identical repeated 32-bit
 * words from a hardware entropy source with PAL_ERR_IO.
 */
pal_status_t pal_entropy_resolve_seed(
    const pal_hal_t *hal,
    pal_entropy_mode_t mode,
    uint64_t deterministic_or_fallback_seed,
    pal_prng_t *out_rng,
    pal_entropy_seed_report_t *out_report
);

#endif /* PALIMPSEST_PAL_ENTROPY_H */
