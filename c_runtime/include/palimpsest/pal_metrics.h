#ifndef PALIMPSEST_PAL_METRICS_H
#define PALIMPSEST_PAL_METRICS_H

#include "pal_genome.h"
#include "pal_limits.h"
#include "pal_memory.h"
#include "pal_organism.h"
#include "pal_types.h"

/*
 * Pure-integer / fixed-width tick and run telemetry (NO floating-point or -lm dependency).
 * Derived floating-point summaries live separately in pal_metrics_summary.h/.c.
 */

#define PAL_MAX_GEN_COHORTS 64U

typedef struct {
    uint32_t tick;
    uint32_t population;
    uint32_t births;
    uint32_t deaths;
    uint32_t deaths_by_energy;
    uint32_t deaths_by_lifespan;

    int64_t  energy_sum;
    int32_t  median_energy_x2; /* Exact integer 2x median (e.g. 2 * med for odd N, e[n/2-1]+e[n/2] for even N) */
    uint16_t genome_length_min;
    uint16_t genome_length_max;
    uint32_t genome_length_sum;
    uint16_t genome_length_distribution[PAL_MAX_GENOME_LEN + 1U];

    uint32_t unique_genomes;
    uint16_t unique_genome_counts[PAL_MAX_POPULATION]; /* Multiplicities matching Python Counter */

    uint64_t living_age_sum;
    uint32_t deceased_count_total;
    uint64_t deceased_age_sum_total;

    uint32_t max_generation_living;
    uint32_t max_lineage_depth;

    uint32_t instruction_counts[PAL_NUM_OPCODES];
    uint32_t throttled_instruction_counts_tick[PAL_NUM_OPCODES];
    uint32_t energy_rejected_instruction_counts_tick[PAL_NUM_OPCODES];

    uint32_t tick_virtual_cost;
    uint64_t cumulative_virtual_cost;

    uint32_t resources_consumed_tick;
    uint32_t resources_replenished_tick;
    uint64_t total_env_resources;

    uint32_t memory_used_bytes;
    uint32_t peak_memory_used_bytes_tick;
    uint32_t memory_budget_bytes;
    uint8_t  has_memory_budget;
    uint8_t  has_execution_budget;
    uint8_t  _pad0[2];
    uint32_t memory_allocation_failures_cumulative;

    uint32_t execution_budget_per_tick;
    uint32_t executing_organisms;
    uint32_t execution_budget_throttles_tick;
    uint32_t instructions_attempted_tick;
    uint32_t instructions_executed_tick;
    uint32_t instructions_blocked_by_budget_tick;
    uint32_t instructions_rejected_by_energy_tick;

    uint32_t reproduction_attempts_tick;
    uint32_t reproduction_successes_tick;
    uint32_t reproduction_failures_by_reason_tick[PAL_NUM_REPRO_FAIL_REASONS];
} pal_tick_metrics_t;

typedef struct {
    uint32_t total_organisms;
    uint32_t currently_living;
    uint32_t deceased_count;
    uint32_t total_reproductions;
    uint32_t total_mutations;
    uint32_t _pad;
    uint64_t deceased_age_sum;
} pal_gen_cohort_t;

typedef struct {
    uint64_t         seed;
    uint32_t         ticks_requested;
    uint32_t         ticks_executed;
    uint32_t         extinct_at_tick;
    uint8_t          has_extinct;
    uint8_t          lineage_capacity_exhausted;
    uint8_t          cohort_overflowed;
    uint8_t          has_memory_budget;
    uint8_t          has_execution_budget;
    uint8_t          _pad0[3];
    uint32_t         lineage_exhausted_tick;
    uint32_t         final_population;
    uint32_t         peak_population;
    uint32_t         total_births;
    uint32_t         total_deaths;
    uint32_t         total_mutations;
    uint32_t         max_generation_reached;
    uint32_t         max_lineage_depth;
    uint32_t         lineage_nodes_recorded;

    uint64_t         cumulative_virtual_execution_cost;
    uint32_t         cumulative_instruction_counts[PAL_NUM_OPCODES];
    uint64_t         total_resources_consumed;
    uint64_t         total_resources_replenished;

    uint32_t         memory_budget_bytes;
    uint32_t         peak_memory_used_bytes;
    uint32_t         final_memory_used_bytes;
    uint32_t         total_memory_allocation_failures;

    uint32_t         execution_budget_per_tick;
    uint32_t         total_execution_budget_throttles;
    uint32_t         total_instructions_attempted;
    uint32_t         total_instructions_executed;
    uint32_t         total_instructions_blocked_by_budget;
    uint32_t         total_instructions_rejected_by_energy;
    uint32_t         cumulative_throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t         cumulative_energy_rejected_instruction_counts[PAL_NUM_OPCODES];

    uint32_t         total_reproduction_attempts;
    uint32_t         total_reproduction_failures_by_reason[PAL_NUM_REPRO_FAIL_REASONS];

    uint32_t         deceased_count_total;
    uint64_t         deceased_age_sum_total;
    uint64_t         executing_organism_ticks_total;
    uint64_t         lifetime_virtual_cost_all_orgs;
    uint32_t         total_organisms_created;
    uint32_t         max_cohort_generation;
    pal_gen_cohort_t cohorts[PAL_MAX_GEN_COHORTS];
} pal_run_summary_t;

void pal_tick_metrics_zero(pal_tick_metrics_t *tm);
void pal_run_summary_zero(pal_run_summary_t *rs);

/*
 * Populate living-population integer aggregates (energy sum, exact 2x median, length
 * histogram, unique genome count & multiplicities, living age sum, max generation)
 * cleanly without floating point or heap allocation.
 */
pal_status_t pal_metrics_compute_living_aggregates(
    const pal_organism_t *organisms,
    const pal_genome_t *genomes,
    const uint16_t *living_slots,
    uint32_t living_count,
    pal_tick_metrics_t *inout_tm
);

#endif /* PALIMPSEST_PAL_METRICS_H */
