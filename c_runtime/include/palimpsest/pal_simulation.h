#ifndef PALIMPSEST_PAL_SIMULATION_H
#define PALIMPSEST_PAL_SIMULATION_H

#include "pal_env.h"
#include "pal_genome.h"
#include "pal_interp.h"
#include "pal_limits.h"
#include "pal_lineage.h"
#include "pal_memory.h"
#include "pal_metrics.h"
#include "pal_organism.h"
#include "pal_prng.h"
#include "pal_repro.h"
#include "pal_types.h"

/*
 * Complete M2.1.3 Simulation Configuration and Runtime Arena State.
 * Supports deterministic initialization, full tick stepping, reproduction hooks,
 * deferred newborn activation, survivor compaction, and pure-integer telemetry.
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
    pal_repro_config_t         reproduction;
    pal_exec_cost_profile_t    execution_profile;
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
    uint16_t              turn_order_scratch[PAL_MAX_POPULATION];
    uint16_t              new_children_slots[PAL_MAX_POPULATION];

    int32_t               next_organism_id;
    uint32_t              peak_population;
    uint32_t              current_tick;
    uint32_t              ticks_executed;
    uint32_t              extinct_at_tick;
    uint32_t              lineage_exhausted_tick;
    uint32_t              peak_memory_used_bytes;
    uint32_t              final_memory_used_bytes;
    uint32_t              init_alloc_failures;

    uint32_t              total_births;
    uint32_t              total_deaths;
    uint32_t              total_execution_throttles;
    uint32_t              total_instructions_attempted;
    uint32_t              total_instructions_executed;
    uint32_t              total_instructions_blocked_by_budget;
    uint32_t              total_instructions_rejected_by_energy;
    uint32_t              total_reproduction_attempts;

    uint64_t              cumulative_virtual_cost;
    uint32_t              cumulative_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              cumulative_throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              cumulative_energy_rejected_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              total_reproduction_failures_by_reason[PAL_NUM_REPRO_FAIL_REASONS];

    uint32_t              deceased_count_total;
    uint64_t              deceased_age_sum_total;
    uint64_t              total_mutations_all_orgs;
    uint64_t              lifetime_virtual_cost_all_orgs;
    uint64_t              executing_organism_ticks_total;
    uint32_t              max_generation_reached;
    uint32_t              max_cohort_generation;
    pal_gen_cohort_t      cohorts[PAL_MAX_GEN_COHORTS];

    uint8_t               initialized;
    uint8_t               has_extinct;
    uint8_t               lineage_capacity_exhausted;
    uint8_t               cohort_overflowed;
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

/* Advance simulation by one deterministic timestep (pure integer telemetry; zero -lm). */
pal_status_t pal_sim_step(pal_sim_t *sim, pal_tick_metrics_t *out_metrics);

/* Populate summary from current simulation state without advancing ticks. */
pal_status_t pal_sim_get_summary(const pal_sim_t *sim, pal_run_summary_t *out_summary);

/*
 * Run up to `sim->config.ticks` steps, stopping early if `stop_on_extinction`
 * is enabled or `PAL_MAX_LINEAGE_NODES` is exhausted cleanly (`PAL_ERR_CAPACITY`).
 */
pal_status_t pal_sim_run(
    pal_sim_t *sim,
    pal_tick_metrics_t *out_tick_history,
    size_t max_tick_history,
    pal_run_summary_t *out_summary
);

#endif /* PALIMPSEST_PAL_SIMULATION_H */
