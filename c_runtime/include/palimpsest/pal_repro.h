#ifndef PALIMPSEST_PAL_REPRO_H
#define PALIMPSEST_PAL_REPRO_H

#include "pal_env.h"
#include "pal_genome.h"
#include "pal_limits.h"
#include "pal_lineage.h"
#include "pal_memory.h"
#include "pal_mutate.h"
#include "pal_organism.h"
#include "pal_prng.h"
#include "pal_types.h"

/*
 * Bounded C99 asexual reproduction engine matching src/palimpsest/reproduction.py.
 * Enforces Prepare/Commit invariants: all gates, inherited mutation, modeled memory
 * admission, and C structural capacities validate before any Commit state mutation.
 */

typedef struct {
    int32_t  reproduction_energy_threshold;
    int32_t  reproduction_energy_cost;
    int32_t  offspring_initial_energy;
    uint32_t min_reproduction_age;
    uint64_t mutation_rate_q32; /* PAL_Q32_ONE scale [0, 2^32] */
    uint16_t min_genome_length;
    uint16_t max_genome_length;
    uint8_t  _pad[4];
} pal_repro_config_t;

typedef bool (*pal_repro_mem_check_fn)(uint16_t child_len, void *user_ctx);
typedef void (*pal_repro_mem_fail_fn)(void *user_ctx);
typedef void (*pal_repro_mem_alloc_fn)(uint16_t child_len, void *user_ctx);
typedef bool (*pal_repro_struct_check_fn)(void *user_ctx);

typedef struct {
    pal_repro_mem_check_fn    memory_check_fn;
    pal_repro_mem_fail_fn     on_mem_fail_fn;
    pal_repro_mem_alloc_fn    on_mem_allocated_fn;
    pal_repro_struct_check_fn structural_check_fn;
    pal_mutation_event_buf_t *mutation_events;
    pal_mutation_event_cb_t   mutation_cb;
    void                     *user_ctx;
} pal_repro_hooks_t;

typedef struct {
    pal_slot_arena_t      *org_arena;
    pal_slot_arena_t      *genome_arena;
    pal_organism_t        *organisms;
    pal_genome_t          *genomes;
    pal_lineage_tracker_t *lineage;
    int32_t               *next_organism_id;
    uint32_t              *failure_reason_counts; /* Optional [PAL_NUM_REPRO_FAIL_REASONS] */
    uint32_t               pending_lineage_births;
    uint8_t                defer_lineage_record;
    uint8_t                _pad[3];
} pal_repro_runtime_t;

typedef struct {
    uint8_t             spawned;
    uint8_t             failed;
    uint8_t             fail_reason; /* pal_repro_fail_reason_t when failed != 0 */
    uint8_t             _pad;
    int32_t             child_id;
    uint16_t            child_x;
    uint16_t            child_y;
    uint16_t            child_org_slot;
    uint16_t            child_genome_slot;
    pal_mutate_result_t mutate_result;
} pal_repro_result_t;

void pal_repro_config_default(pal_repro_config_t *cfg);
pal_status_t pal_repro_config_validate(const pal_repro_config_t *cfg);
void pal_repro_result_zero(pal_repro_result_t *res);

/*
 * Attempt asexual reproduction for `parent`.
 * Returns PAL_OK both on birth (`out_result->spawned == 1`) and on Python-domain gate
 * failures (`out_result->failed == 1`). Returns PAL_ERR_CAPACITY / PAL_ERR_OVERFLOW
 * before Commit if structural C capacities (arenas, lineage, IDs) are exhausted.
 */
pal_status_t pal_repro_attempt(
    const pal_repro_config_t *cfg,
    pal_organism_t *parent,
    const pal_genome_t *parent_genome,
    pal_environment_t *env,
    pal_prng_t *rng,
    uint32_t current_population,
    uint32_t tick,
    uint8_t prefer_adjacent,
    pal_repro_runtime_t *rt,
    const pal_repro_hooks_t *hooks,
    pal_repro_result_t *out_result
);

#endif /* PALIMPSEST_PAL_REPRO_H */
