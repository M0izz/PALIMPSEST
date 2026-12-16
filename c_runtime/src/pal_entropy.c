#include "palimpsest/pal_entropy.h"

static bool words_healthy(const uint32_t words[2]) {
    /* Continuous health check against stuck-at-0, stuck-at-all-1s, or immediate 32b repetition */
    if ((words[0] == 0U && words[1] == 0U) ||
        (words[0] == UINT32_MAX && words[1] == UINT32_MAX) ||
        words[0] == words[1]) {
        return false;
    }
    return true;
}

pal_status_t pal_entropy_resolve_seed(
    const pal_hal_t *hal,
    pal_entropy_mode_t mode,
    uint64_t deterministic_or_fallback_seed,
    pal_prng_t *out_rng,
    pal_entropy_seed_report_t *out_report
) {
    pal_entropy_seed_report_t rep;
    pal_status_t st;

    if (out_report == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    rep.resolved_seed = UINT64_C(0);
    rep.raw_words[0] = 0U;
    rep.raw_words[1] = 0U;
    rep.mode_used = mode;
    rep.hw_status = PAL_OK;
    rep.used_hardware_entropy = 0U;
    rep.used_authorized_fallback = 0U;
    rep._pad[0] = 0U;
    rep._pad[1] = 0U;

    if (mode == PAL_ENTROPY_MODE_DETERMINISTIC) {
        rep.resolved_seed = deterministic_or_fallback_seed;
        if (out_rng != NULL) {
            pal_prng_seed(out_rng, rep.resolved_seed);
        }
        *out_report = rep;
        return PAL_OK;
    }

    if (mode != PAL_ENTROPY_MODE_HARDWARE_SEEDED &&
        mode != PAL_ENTROPY_MODE_AUTHORIZED_FALLBACK) {
        return PAL_ERR_INVALID_ARG;
    }

    if (hal == NULL) {
        st = PAL_ERR_UNSUPPORTED;
    } else {
        st = pal_hal_get_entropy(hal, rep.raw_words, 2U);
        if (st == PAL_OK && !words_healthy(rep.raw_words)) {
            st = PAL_ERR_IO;
        }
    }
    rep.hw_status = st;

    if (st == PAL_OK) {
        rep.resolved_seed = ((uint64_t)rep.raw_words[1] << 32) | (uint64_t)rep.raw_words[0];
        rep.used_hardware_entropy = 1U;
        if (out_rng != NULL) {
            pal_prng_seed(out_rng, rep.resolved_seed);
        }
        *out_report = rep;
        return PAL_OK;
    }

    if (mode == PAL_ENTROPY_MODE_HARDWARE_SEEDED) {
        /* Fail closed: never masquerade fallback/deterministic entropy as hardware entropy */
        *out_report = rep;
        return st;
    }

    rep.resolved_seed = deterministic_or_fallback_seed;
    rep.used_authorized_fallback = 1U;
    if (out_rng != NULL) {
        pal_prng_seed(out_rng, rep.resolved_seed);
    }
    *out_report = rep;
    return PAL_OK;
}
