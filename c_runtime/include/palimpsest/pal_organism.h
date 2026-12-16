#ifndef PALIMPSEST_PAL_ORGANISM_H
#define PALIMPSEST_PAL_ORGANISM_H

#include "pal_limits.h"
#include "pal_types.h"

/*
 * Fixed-width C99 organism state matching src/palimpsest/organism.py.
 * Intent notes:
 *   - `genome` sits in parallel `pal_genome_t` arena referenced by `genome_slot`.
 *   - Python's dynamic `mutation_history: list[MutationEvent]` is summarized here
 *     by scalar `mutation_count` + `inherited_mutation_count` without heap lists.
 */
typedef struct {
    int32_t  organism_id;
    int32_t  parent_id;
    int32_t  energy;
    int32_t  max_energy;
    int32_t  stored_resources;
    int32_t  r_sense;
    uint32_t age;
    uint32_t max_lifespan;
    uint32_t birth_tick;
    uint32_t death_tick;
    uint32_t execution_count;
    uint32_t virtual_cost_total;
    uint32_t generation;
    uint32_t reproduction_count;
    uint32_t reproduction_attempts;
    uint32_t reproduction_failures;
    uint32_t mutation_count;
    uint16_t inherited_mutation_count;
    uint16_t grid_x;
    uint16_t grid_y;
    uint16_t pc;
    uint16_t genome_slot;
    uint8_t  alive;
    uint8_t  permanently_halted;
    uint8_t  reproduced_this_tick;
    uint8_t  death_cause;
    uint8_t  _pad[2];
} pal_organism_t;

pal_status_t pal_organism_init_founder(
    pal_organism_t *org,
    int32_t organism_id,
    uint16_t genome_slot,
    int32_t initial_energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y
);

pal_status_t pal_organism_init_child(
    pal_organism_t *org,
    int32_t organism_id,
    int32_t parent_id,
    uint16_t genome_slot,
    int32_t initial_energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y,
    uint32_t generation,
    uint32_t birth_tick,
    uint16_t inherited_mutation_count
);

pal_status_t pal_organism_validate(const pal_organism_t *org);
bool pal_organism_is_founder(const pal_organism_t *org);

#endif /* PALIMPSEST_PAL_ORGANISM_H */
