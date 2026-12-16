#include <stddef.h>
#include "palimpsest/pal_limits.h"
#include "palimpsest/pal_types.h"
#include "palimpsest/pal_prng.h"
#include "palimpsest/pal_isa.h"
#include "palimpsest/pal_genome.h"
#include "palimpsest/pal_memory.h"
#include "palimpsest/pal_env.h"
#include "palimpsest/pal_organism.h"
#include "palimpsest/pal_lineage.h"
#include "palimpsest/pal_mutate.h"
#include "palimpsest/pal_repro.h"
#include "palimpsest/pal_interp.h"
#include "palimpsest/pal_metrics.h"
#include "palimpsest/pal_metrics_summary.h"
#include "palimpsest/pal_simulation.h"
#include "emu_uart.h"

#define PAL_M214_MAGIC UINT32_C(0x4D323134) /* "M214" */
#define PAL_M214_NUM_CONDS 5U
#define PAL_M214_MAX_TICKS 120U

typedef struct {
    uint64_t rng_state;
    uint64_t rng_inc;
    uint64_t cumulative_virtual_execution_cost;
    uint64_t total_resources_consumed;
    uint64_t total_resources_replenished;
    int64_t  final_energy_sum;

    double   final_shannon_diversity;
    double   final_mean_energy;
    double   final_median_energy;
    double   final_mean_genome_length;
    double   final_genetic_diversity_ratio;
    double   peak_memory_utilization;
    double   mean_execution_budget_utilization;
    double   mean_virtual_cost_per_organism_tick;
    double   mean_virtual_cost_per_organism_lifetime;

    uint32_t status;
    uint32_t ticks_executed;
    uint32_t has_extinct;
    uint32_t extinct_at_tick;
    uint32_t final_population;
    uint32_t peak_population;
    uint32_t total_births;
    uint32_t total_deaths;
    uint32_t total_mutations;
    uint32_t total_reproduction_attempts;
    uint32_t max_generation_reached;
    uint32_t max_lineage_depth;
    uint32_t lineage_count;
    uint32_t final_unique_genomes;
    uint32_t final_genome_length_min;
    uint32_t final_genome_length_max;
    uint32_t has_memory_budget;
    uint32_t memory_budget_bytes;
    uint32_t peak_memory_used_bytes;
    uint32_t final_memory_used_bytes;
    uint32_t total_memory_allocation_failures;
    uint32_t has_execution_budget;
    uint32_t execution_budget_per_tick;
    uint32_t total_execution_budget_throttles;
    uint32_t total_instructions_attempted;
    uint32_t total_instructions_executed;
    uint32_t total_instructions_blocked_by_budget;
    uint32_t total_instructions_rejected_by_energy;

    uint32_t repro_failures[PAL_NUM_REPRO_FAIL_REASONS];
    uint32_t throttled_counts[PAL_NUM_OPCODES];
    uint32_t rejected_counts[PAL_NUM_OPCODES];
    uint32_t insn_counts[PAL_NUM_OPCODES];
    uint16_t genome_length_dist[PAL_MAX_GENOME_LEN + 1U];
    uint16_t _pad_gl[1];
} pal_m214_cond_out_t;

typedef struct {
    uint32_t            magic;
    uint32_t            completed_mask;
    uint64_t            seed;
    pal_m214_cond_out_t conds[PAL_M214_NUM_CONDS];
} pal_m214_report_t;

volatile uint64_t g_m214_seed;
volatile pal_m214_report_t g_m214_report;

static pal_sim_t g_sim;
static pal_tick_metrics_t g_hist[PAL_M214_MAX_TICKS];

static void init_exploratory_mutator(pal_genome_t *g) {
    static const pal_instruction_t prog[9] = {
        { PAL_OP_SENSE,      2 },
        { PAL_OP_MOVE,       4 },
        { PAL_OP_GATHER,     0 },
        { PAL_OP_METABOLIZE, 0 },
        { PAL_OP_SKIP_IF,    3 },
        { PAL_OP_HALT,       0 },
        { PAL_OP_REPRODUCE,  0 },
        { PAL_OP_MUTATE,     1 },
        { PAL_OP_HALT,       0 }
    };
    (void)pal_genome_init(g, prog, 9U, PAL_MIN_GENOME_LEN, PAL_MAX_GENOME_LEN);
}

static void build_m12_base_cfg(pal_sim_config_t *cfg, uint64_t seed) {
    pal_sim_config_default(cfg);
    cfg->seed = seed;
    cfg->ticks = PAL_M214_MAX_TICKS;
    cfg->initial_population = 16U;
    cfg->initial_energy = 24;
    cfg->max_energy = 64;
    cfg->max_lifespan = 60U;
    cfg->stop_on_extinction = 1U;
    cfg->env.width = 10U;
    cfg->env.height = 10U;
    cfg->env.initial_cell_resources = 14;
    cfg->env.initial_resource_jitter = 4;
    cfg->env.max_cell_resources = 24;
    cfg->env.replenish_rate = 2;
    cfg->env.cell_capacity = 3U;
    cfg->env.max_population = 64U;
    cfg->env.max_gather_per_op = 6;
    cfg->env.max_cargo_resources = 24;
    cfg->env.energy_per_resource = 3;
    cfg->max_instructions_per_tick = 16U;
    cfg->basal_metabolic_cost = 1;
    cfg->min_genome_length = 1U;
    cfg->max_genome_length = 64U;
    cfg->reproduction.reproduction_energy_threshold = 28;
    cfg->reproduction.reproduction_energy_cost = 14;
    cfg->reproduction.offspring_initial_energy = 14;
    cfg->reproduction.min_reproduction_age = 2U;
    (void)pal_prob_thresh_from_ppm(60000U, &cfg->reproduction.mutation_rate_q32);
    cfg->reproduction.min_genome_length = 1U;
    cfg->reproduction.max_genome_length = 64U;
}

static void capture_cond(
    uint32_t c_idx,
    pal_status_t status,
    const pal_sim_t *sim,
    const pal_run_summary_t *rs,
    const pal_tick_metrics_t *hist,
    uint32_t hist_len
) {
    pal_m214_cond_out_t *o = (pal_m214_cond_out_t *)&g_m214_report.conds[c_idx];
    pal_tick_summary_t ts;
    pal_run_float_summary_t fs;
    size_t i;

    o->status = (uint32_t)status;
    o->rng_state = sim->rng.state;
    o->rng_inc = sim->rng.inc;
    o->cumulative_virtual_execution_cost = rs->cumulative_virtual_execution_cost;
    o->total_resources_consumed = rs->total_resources_consumed;
    o->total_resources_replenished = rs->total_resources_replenished;

    o->ticks_executed = rs->ticks_executed;
    o->has_extinct = rs->has_extinct;
    o->extinct_at_tick = rs->extinct_at_tick;
    o->final_population = rs->final_population;
    o->peak_population = rs->peak_population;
    o->total_births = rs->total_births;
    o->total_deaths = rs->total_deaths;
    o->total_mutations = rs->total_mutations;
    o->total_reproduction_attempts = rs->total_reproduction_attempts;
    o->max_generation_reached = rs->max_generation_reached;
    o->max_lineage_depth = rs->max_lineage_depth;
    o->lineage_count = sim->lineage.count;

    o->has_memory_budget = rs->has_memory_budget;
    o->memory_budget_bytes = rs->memory_budget_bytes;
    o->peak_memory_used_bytes = rs->peak_memory_used_bytes;
    o->final_memory_used_bytes = rs->final_memory_used_bytes;
    o->total_memory_allocation_failures = rs->total_memory_allocation_failures;

    o->has_execution_budget = rs->has_execution_budget;
    o->execution_budget_per_tick = rs->execution_budget_per_tick;
    o->total_execution_budget_throttles = rs->total_execution_budget_throttles;
    o->total_instructions_attempted = rs->total_instructions_attempted;
    o->total_instructions_executed = rs->total_instructions_executed;
    o->total_instructions_blocked_by_budget = rs->total_instructions_blocked_by_budget;
    o->total_instructions_rejected_by_energy = rs->total_instructions_rejected_by_energy;

    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        o->repro_failures[i] = rs->total_reproduction_failures_by_reason[i];
    }
    for (i = 0U; i < PAL_NUM_OPCODES; ++i) {
        o->throttled_counts[i] = rs->cumulative_throttled_instruction_counts[i];
        o->rejected_counts[i] = rs->cumulative_energy_rejected_instruction_counts[i];
        o->insn_counts[i] = rs->cumulative_instruction_counts[i];
    }

    (void)pal_metrics_summarize_run(rs, hist, hist_len, &fs);
    o->peak_memory_utilization = (fs.has_peak_memory_utilization != 0U) ? fs.peak_memory_utilization : -1.0;
    o->mean_execution_budget_utilization =
        (fs.has_mean_execution_utilization != 0U) ? fs.mean_execution_budget_utilization : -1.0;
    o->mean_virtual_cost_per_organism_tick = fs.mean_virtual_cost_per_organism_tick;
    o->mean_virtual_cost_per_organism_lifetime = fs.mean_virtual_cost_per_organism_lifetime;

    if (hist_len > 0U) {
        const pal_tick_metrics_t *last = &hist[hist_len - 1U];
        (void)pal_metrics_summarize_tick(last, &ts);
        o->final_energy_sum = last->energy_sum;
        o->final_unique_genomes = last->unique_genomes;
        o->final_genome_length_min = (uint32_t)last->genome_length_min;
        o->final_genome_length_max = (uint32_t)last->genome_length_max;
        o->final_shannon_diversity = ts.shannon_diversity;
        o->final_mean_energy = ts.mean_energy;
        o->final_median_energy = ts.median_energy;
        o->final_mean_genome_length = ts.mean_genome_length;
        o->final_genetic_diversity_ratio = ts.genetic_diversity_ratio;
        for (i = 0U; i <= PAL_MAX_GENOME_LEN; ++i) {
            o->genome_length_dist[i] = last->genome_length_distribution[i];
        }
    } else {
        o->final_energy_sum = 0;
        o->final_unique_genomes = 0U;
        o->final_genome_length_min = 0U;
        o->final_genome_length_max = 0U;
        o->final_shannon_diversity = 0.0;
        o->final_mean_energy = 0.0;
        o->final_median_energy = 0.0;
        o->final_mean_genome_length = 0.0;
        o->final_genetic_diversity_ratio = 0.0;
        for (i = 0U; i <= PAL_MAX_GENOME_LEN; ++i) {
            o->genome_length_dist[i] = 0U;
        }
    }
    o->_pad_gl[0] = 0U;
}

int main(void) {
    pal_genome_t tmpls[2];
    pal_sim_config_t cfg;
    pal_run_summary_t rs;
    pal_status_t st;
    uint64_t seed = g_m214_seed;
    uint32_t c_idx;

    if (seed == UINT64_C(0)) {
        seed = UINT64_C(20261215);
    }

    g_m214_report.magic = PAL_M214_MAGIC;
    g_m214_report.completed_mask = 0U;
    g_m214_report.seed = seed;

    (void)pal_genome_init_default_forager(&tmpls[0]);
    init_exploratory_mutator(&tmpls[1]);

    for (c_idx = 0U; c_idx < PAL_M214_NUM_CONDS; ++c_idx) {
        build_m12_base_cfg(&cfg, seed);
        if (c_idx == 1U || c_idx == 3U) {
            (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 8192U);
        }
        if (c_idx == 2U || c_idx == 3U) {
            pal_exec_cost_profile_asymmetric(&cfg.execution_profile, 18U);
        } else if (c_idx == 4U) {
            pal_exec_cost_profile_uniform_capped(&cfg.execution_profile, 4U, 18U);
        }

        st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
        if (st == PAL_OK) {
            st = pal_sim_run(&g_sim, g_hist, PAL_M214_MAX_TICKS, &rs);
        } else {
            pal_run_summary_zero(&rs);
        }
        capture_cond(c_idx, st, &g_sim, &rs, g_hist, rs.ticks_executed);
        g_m214_report.completed_mask |= (UINT32_C(1) << c_idx);
    }

    emu_uart_puts("M214_OK\n");
    return 0;
}
