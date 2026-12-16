#ifndef PALIMPSEST_PAL_PRNG_H
#define PALIMPSEST_PAL_PRNG_H

#include "pal_types.h"

/*
 * PAL_PRNG_PCG32_V1: Cross-language deterministic PRNG contract.
 *
 * State: 16 bytes (state, inc). No global state; all arithmetic strictly unsigned
 * modulo 2^64 / 2^32.
 *
 * Seed-to-state mapping:
 *   1. SplitMix64(seed) -> init_state
 *   2. SplitMix64(updated) -> init_seq
 *   3. state = 0, inc = (init_seq << 1) | 1
 *   4. step once; state += init_state; step once
 */

#define PAL_PRNG_PCG32_V1_MAGIC UINT32_C(0x50434731) /* "PCG1" */
#define PAL_Q32_ONE             UINT64_C(0x100000000)

typedef struct {
    uint64_t state;
    uint64_t inc;
} pal_prng_t;

void pal_prng_seed(pal_prng_t *rng, uint64_t seed);
uint32_t pal_prng_next_u32(pal_prng_t *rng);

/*
 * Unbiased bounded integer in [0, bound) via Lemire/OpenBSD modulo rejection.
 * Returns 0 without advancing state if bound <= 1.
 * Checked variant returns PAL_ERR_INVALID_ARG without modifying state if bound == 0.
 */
uint32_t pal_prng_below(pal_prng_t *rng, uint32_t bound);
pal_status_t pal_prng_below_checked(pal_prng_t *rng, uint32_t bound, uint32_t *out);

/* Inclusive integer in [lo, hi]; returns PAL_ERR_INVALID_ARG if hi < lo or NULL. */
pal_status_t pal_prng_range_i32(pal_prng_t *rng, int32_t lo, int32_t hi, int32_t *out);

/*
 * Exact Q0.32 probability threshold conversion from parts-per-million [0, 1000000].
 * Returns floor((ppm * 2^32 + 500000) / 1000000) in [0, 2^32].
 */
pal_status_t pal_prob_thresh_from_ppm(uint32_t ppm, uint64_t *out_thresh_q32);

/*
 * Bernoulli trial matching Python `Pcg32Random.bernoulli_q32`:
 *   - thresh_q32 > PAL_Q32_ONE: invalid; unchecked returns false without modifying state,
 *     checked returns PAL_ERR_INVALID_ARG without modifying state.
 *   - thresh_q32 == 0: returns false immediately (zero RNG draws, rate == 0.0).
 *   - 0 < thresh_q32 <= PAL_Q32_ONE: draws one uint32_t `r` and returns ((uint64_t)r < thresh_q32).
 */
bool pal_prng_bernoulli_q32(pal_prng_t *rng, uint64_t thresh_q32);
pal_status_t pal_prng_bernoulli_q32_checked(pal_prng_t *rng, uint64_t thresh_q32, bool *out);

/*
 * Reverse Fisher-Yates shuffle matching Python Pcg32Random.shuffle:
 *   for i = count - 1 down to 1: j = below(i + 1), swap(items[i], items[j])
 * Consumes 0 RNG draws when count <= 1.
 */
pal_status_t pal_prng_shuffle_u16(pal_prng_t *rng, uint16_t *items, size_t count);

#endif /* PALIMPSEST_PAL_PRNG_H */
