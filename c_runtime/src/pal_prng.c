#include "palimpsest/pal_prng.h"

static uint64_t pal_splitmix64(uint64_t *x) {
    uint64_t z;
    *x += UINT64_C(0x9E3779B97F4A7C15);
    z = *x;
    z = (z ^ (z >> 30U)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27U)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31U);
}

void pal_prng_seed(pal_prng_t *rng, uint64_t seed) {
    uint64_t s;
    uint64_t init_state;
    uint64_t init_seq;

    if (rng == NULL) {
        return;
    }

    s = seed;
    init_state = pal_splitmix64(&s);
    init_seq = pal_splitmix64(&s);

    rng->state = UINT64_C(0);
    rng->inc = (init_seq << 1U) | UINT64_C(1);
    (void)pal_prng_next_u32(rng);
    rng->state += init_state;
    (void)pal_prng_next_u32(rng);
}

uint32_t pal_prng_next_u32(pal_prng_t *rng) {
    uint64_t oldstate;
    uint32_t xorshifted;
    uint32_t rot;

    if (rng == NULL) {
        return 0U;
    }

    oldstate = rng->state;
    rng->state = oldstate * UINT64_C(6364136223846793005) + rng->inc;
    xorshifted = (uint32_t)(((oldstate >> 18U) ^ oldstate) >> 27U);
    rot = (uint32_t)(oldstate >> 59U);
    return (xorshifted >> rot) | (xorshifted << ((0U - rot) & 31U));
}

uint32_t pal_prng_below(pal_prng_t *rng, uint32_t bound) {
    uint32_t out = 0U;
    (void)pal_prng_below_checked(rng, bound, &out);
    return out;
}

pal_status_t pal_prng_below_checked(pal_prng_t *rng, uint32_t bound, uint32_t *out) {
    uint32_t threshold;

    if (rng == NULL || out == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (bound == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (bound == 1U) {
        *out = 0U;
        return PAL_OK;
    }

    threshold = (uint32_t)(0U - bound) % bound;
    for (;;) {
        uint32_t r = pal_prng_next_u32(rng);
        if (r >= threshold) {
            *out = r % bound;
            return PAL_OK;
        }
    }
}

pal_status_t pal_prng_range_i32(pal_prng_t *rng, int32_t lo, int32_t hi, int32_t *out) {
    int64_t diff;
    uint64_t span;
    uint32_t offset;

    if (rng == NULL || out == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (hi < lo) {
        return PAL_ERR_INVALID_ARG;
    }

    diff = (int64_t)hi - (int64_t)lo;
    span = (uint64_t)diff + UINT64_C(1);
    if (span > (uint64_t)UINT32_MAX) {
        return PAL_ERR_OVERFLOW;
    }

    offset = pal_prng_below(rng, (uint32_t)span);
    *out = (int32_t)((int64_t)lo + (int64_t)offset);
    return PAL_OK;
}

pal_status_t pal_prob_thresh_from_ppm(uint32_t ppm, uint64_t *out_thresh_q32) {
    if (out_thresh_q32 == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (ppm > UINT32_C(1000000)) {
        return PAL_ERR_INVALID_ARG;
    }

    *out_thresh_q32 = ((uint64_t)ppm * PAL_Q32_ONE + UINT64_C(500000)) / UINT64_C(1000000);
    return PAL_OK;
}

bool pal_prng_bernoulli_q32(pal_prng_t *rng, uint64_t thresh_q32) {
    bool out = false;
    (void)pal_prng_bernoulli_q32_checked(rng, thresh_q32, &out);
    return out;
}

pal_status_t pal_prng_bernoulli_q32_checked(pal_prng_t *rng, uint64_t thresh_q32, bool *out) {
    uint32_t draw;

    if (rng == NULL || out == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (thresh_q32 > PAL_Q32_ONE) {
        return PAL_ERR_INVALID_ARG;
    }
    if (thresh_q32 == UINT64_C(0)) {
        *out = false;
        return PAL_OK;
    }

    draw = pal_prng_next_u32(rng);
    *out = ((uint64_t)draw < thresh_q32);
    return PAL_OK;
}

pal_status_t pal_prng_shuffle_u16(pal_prng_t *rng, uint16_t *items, size_t count) {
    size_t i;

    if (rng == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (count > 0U && items == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (count <= 1U) {
        return PAL_OK;
    }
    if (count > (size_t)UINT32_MAX) {
        return PAL_ERR_OVERFLOW;
    }

    for (i = count - 1U; i > 0U; --i) {
        uint32_t j = pal_prng_below(rng, (uint32_t)(i + 1U));
        uint16_t tmp = items[i];
        items[i] = items[j];
        items[j] = tmp;
    }
    return PAL_OK;
}
