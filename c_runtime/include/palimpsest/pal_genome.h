#ifndef PALIMPSEST_PAL_GENOME_H
#define PALIMPSEST_PAL_GENOME_H

#include "pal_isa.h"
#include "pal_limits.h"
#include "pal_types.h"

/*
 * Fixed-capacity bounded genome representation. Zero dynamic allocation.
 */
typedef struct {
    uint16_t          length;
    pal_instruction_t code[PAL_MAX_GENOME_LEN];
} pal_genome_t;

pal_status_t pal_genome_init(
    pal_genome_t *genome,
    const pal_instruction_t *insns,
    size_t length,
    uint16_t min_length,
    uint16_t max_length
);

pal_status_t pal_genome_validate(
    const pal_genome_t *genome,
    uint16_t min_length,
    uint16_t max_length
);

pal_status_t pal_genome_get(
    const pal_genome_t *genome,
    size_t index,
    pal_instruction_t *out_inst
);

pal_status_t pal_genome_copy(pal_genome_t *dst, const pal_genome_t *src);
bool pal_genome_equal(const pal_genome_t *a, const pal_genome_t *b);

/* Populates baseline 8-instruction default_forager_genome from Python reference. */
pal_status_t pal_genome_init_default_forager(pal_genome_t *genome);

#endif /* PALIMPSEST_PAL_GENOME_H */
