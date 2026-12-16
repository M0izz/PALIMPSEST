#ifndef PALIMPSEST_PAL_TYPES_H
#define PALIMPSEST_PAL_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    PAL_OK = 0,
    PAL_ERR_NULL_ARG = 1,
    PAL_ERR_INVALID_OPCODE = 2,
    PAL_ERR_INVALID_OPERAND = 3,
    PAL_ERR_GENOME_LENGTH = 4,
    PAL_ERR_OUT_OF_BOUNDS = 5,
    PAL_ERR_CAPACITY = 6,
    PAL_ERR_MEMORY_BUDGET = 7,
    PAL_ERR_OVERFLOW = 8,
    PAL_ERR_INVALID_ARG = 9,
    PAL_ERR_UNSUPPORTED = 10,
    PAL_ERR_TIMEOUT = 11,
    PAL_ERR_IO = 12,
    PAL_ERR_CORRUPT = 13
} pal_status_t;

typedef enum {
    PAL_DEATH_NONE = 0,
    PAL_DEATH_ENERGY_EXHAUSTED = 1,
    PAL_DEATH_LIFESPAN_REACHED = 2
} pal_death_cause_t;

typedef enum {
    PAL_REPRO_FAIL_DEAD = 0,
    PAL_REPRO_FAIL_ALREADY_REPRODUCED = 1,
    PAL_REPRO_FAIL_LOW_ENERGY = 2,
    PAL_REPRO_FAIL_LOW_AGE = 3,
    PAL_REPRO_FAIL_MAX_POPULATION = 4,
    PAL_REPRO_FAIL_CELL_FULL = 5,
    PAL_REPRO_FAIL_MEMORY_BUDGET = 6
} pal_repro_fail_reason_t;

/* Explicit unsigned overflow-checked integer arithmetic helpers. */
static inline bool pal_u32_add_checked(uint32_t a, uint32_t b, uint32_t *out) {
    if (out == NULL) {
        return false;
    }
    if (a > (UINT32_MAX - b)) {
        return false;
    }
    *out = a + b;
    return true;
}

static inline bool pal_u32_mul_checked(uint32_t a, uint32_t b, uint32_t *out) {
    uint64_t prod;
    if (out == NULL) {
        return false;
    }
    prod = (uint64_t)a * (uint64_t)b;
    if (prod > (uint64_t)UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)prod;
    return true;
}

static inline bool pal_u64_add_checked(uint64_t a, uint64_t b, uint64_t *out) {
    if (out == NULL) {
        return false;
    }
    if (a > (UINT64_MAX - b)) {
        return false;
    }
    *out = a + b;
    return true;
}

#endif /* PALIMPSEST_PAL_TYPES_H */
