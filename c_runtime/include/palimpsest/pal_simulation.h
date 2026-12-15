#ifndef PALIMPSEST_PAL_SIMULATION_H
#define PALIMPSEST_PAL_SIMULATION_H

#include "pal_env.h"
#include "pal_genome.h"
#include "pal_limits.h"
#include "pal_lineage.h"
#include "pal_memory.h"
#include "pal_organism.h"
#include "pal_prng.h"
#include "pal_types.h"

/*
 * M2.1.0 Simulation Configuration and Runtime Arena State (Initialization Only).
 * Tick execution, VM interpreter, mutation, and reproduction belong to M2.1+.
 */
typedef struct {
    uint64_t                   seed;
    uint32_t                   ticks;
    uint16_t                   initial_population;
    uint16_t                   max_instructions_per_tick;
    int32_t                    initial_energy;
    int32_t                    max_energy;
    uint32_t                   max_lifespan;
    int32_t                    basal_metabolic_cost;
    uint16_t                   min_genome_length;
    uint16_t                   max_genome_length;
    uint8_t                    stop_on_extinction;
    uint8_t                    _pad[3];
    pal_env_config_t           env;
    pal_mem_budget_config_t    memory_budget;
} pal_sim_config_t;

typedef struct {
    pal_sim_config_t      config;
    pal_prng_t            rng;
    pal_environment_t     env;
    pal_lineage_tracker_t lineage;
    pal_mem_accountant_t  memory_accountant;

    pal_organism_t        organisms[PAL_MAX_POPULATION];
    uint8_t               org_in_use[PAL_MAX_POPULATION];
    pal_slot_arena_t      org_arena;

    pal_genome_t          genomes[PAL_MAX_POPULATION];
    uint8_t               genome_in_use[PAL_MAX_POPULATION];
    pal_slot_arena_t      genome_arena;

    uint16_t              living_slots[PAL_MAX_POPULATION];
    uint32_t              living_count;

    pal_coord_t           open_coords_scratch[PAL_MAX_GRID_CELLS];

    int32_t               next_organism_id;
    uint32_t              peak_population;
    uint32_t              current_tick;
    uint32_t              peak_memory_used_bytes;
    uint32_t              final_memory_used_bytes;
    uint32_t              init_alloc_failures;
    uint8_t               initialized;
    uint8_t               _pad[3];
} pal_sim_t;

void pal_sim_config_default(pal_sim_config_t *cfg);
pal_status_t pal_sim_config_validate(const pal_sim_config_t *cfg);

/*
 * Initialize simulation state, environment (row-major with jitter), lineage,
 * and founders under PAL_PRNG_PCG32_V1.
 * On any error, resets `sim` so no partially initialized living/grid/lineage state is exposed.
 */
pal_status_t pal_sim_init(
    pal_sim_t *sim,
    const pal_sim_config_t *cfg,
    const pal_genome_t *founder_templates,
    size_t template_count
);

uint32_t pal_sim_living_genome_inst_sum(const pal_sim_t *sim);

#endif /* PALIMPSEST_PAL_SIMULATION_H */
