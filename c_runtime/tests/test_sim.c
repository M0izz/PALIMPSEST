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

#define PAL_SIM_REPORT_MAGIC UINT32_C(0x50414C36) /* "PAL6" */
#define PAL_SIM_NUM_SCENARIOS 8U
#define PAL_SIM_MAX_SNAP_TICKS 120U
#define PAL_SIM_MAX_SNAP_ORGS  64U

typedef struct {
    int64_t  energy_sum;
    uint64_t cumulative_virtual_cost;
    uint64_t total_env_resources;
    int32_t  median_energy_x2;
    uint32_t tick;
    uint32_t population;
    uint32_t births;
    uint32_t deaths;
    uint32_t deaths_by_energy;
    uint32_t deaths_by_lifespan;
    uint32_t genome_length_sum;
    uint32_t unique_genomes;
    uint32_t max_lineage_depth;
    uint32_t tick_virtual_cost;
    uint32_t resources_consumed_tick;
    uint32_t resources_replenished_tick;
    uint32_t memory_used_bytes;
    uint32_t peak_memory_used_bytes_tick;
    uint32_t memory_allocation_failures_cumulative;
    uint32_t execution_budget_throttles_tick;
    uint32_t instructions_attempted_tick;
    uint32_t instructions_executed_tick;
    uint32_t instructions_blocked_by_budget_tick;
    uint32_t instructions_rejected_by_energy_tick;
    uint32_t reproduction_attempts_tick;
    uint32_t reproduction_successes_tick;
    uint32_t insn_counts[PAL_NUM_OPCODES];
    uint32_t throttled_counts[PAL_NUM_OPCODES];
    uint32_t rejected_counts[PAL_NUM_OPCODES];
    uint32_t repro_fail_counts[PAL_NUM_REPRO_FAIL_REASONS];
} pal_sim_tick_snap_t;

typedef struct {
    int32_t  organism_id;
    int32_t  parent_id;
    int32_t  energy;
    int32_t  stored_resources;
    int32_t  r_sense;
    uint32_t age;
    uint32_t execution_count;
    uint32_t virtual_cost_total;
    uint32_t generation;
    uint32_t reproduction_count;
    uint32_t reproduction_attempts;
    uint32_t reproduction_failures;
    uint32_t mutation_count;
    uint16_t grid_x;
    uint16_t grid_y;
    uint16_t pc;
    uint16_t genome_len;
    uint16_t inherited_mutation_count;
    uint8_t  alive;
    uint8_t  permanently_halted;
    uint8_t  opcodes[16];
    int8_t   operands[16];
} pal_sim_org_snap_t;

typedef struct {
    uint64_t            rng_state;
    uint64_t            rng_inc;
    uint64_t            cumulative_virtual_cost;
    uint64_t            total_resources_consumed;
    uint64_t            total_resources_replenished;
    double              shannon_diversity;
    uint32_t            ticks_executed;
    uint32_t            has_extinct;
    uint32_t            extinct_at_tick;
    uint32_t            final_population;
    uint32_t            peak_population;
    uint32_t            total_births;
    uint32_t            total_deaths;
    uint32_t            total_mutations;
    uint32_t            max_generation_reached;
    uint32_t            max_lineage_depth;
    uint32_t            lineage_count;
    uint32_t            peak_memory_used_bytes;
    uint32_t            final_memory_used_bytes;
    uint32_t            total_memory_allocation_failures;
    uint32_t            total_execution_budget_throttles;
    uint32_t            total_instructions_attempted;
    uint32_t            total_instructions_executed;
    uint32_t            total_instructions_blocked_by_budget;
    uint32_t            total_instructions_rejected_by_energy;
    uint32_t            total_reproduction_attempts;
    uint32_t            ticks_captured;
    uint32_t            env_width;
    uint32_t            env_height;
    uint32_t            final_unique_genomes;
    uint32_t            total_repro_fail_counts[PAL_NUM_REPRO_FAIL_REASONS];
    int32_t             cell_resources[100];
    uint32_t            _pad_align;
    pal_sim_tick_snap_t ticks[PAL_SIM_MAX_SNAP_TICKS];
    pal_sim_org_snap_t  living_orgs[PAL_SIM_MAX_SNAP_ORGS];
} pal_sim_scen_snap_t;

typedef struct {
    uint32_t            magic;
    uint32_t            tests_run;
    uint32_t            tests_passed;
    uint32_t            tests_failed;
    uint32_t            first_fail_line;
    uint32_t            struct_sizes[4];
    uint32_t            _pad;
    pal_sim_scen_snap_t scenarios[PAL_SIM_NUM_SCENARIOS];
} pal_sim_report_t;

volatile pal_sim_report_t g_pal_sim_report;
static pal_sim_t g_sim;
static pal_tick_metrics_t g_hist[PAL_SIM_MAX_SNAP_TICKS];

static void check(bool cond, const char *name, uint32_t line) {
    g_pal_sim_report.tests_run++;
    if (cond) {
        g_pal_sim_report.tests_passed++;
        emu_uart_puts("PASS ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    } else {
        g_pal_sim_report.tests_failed++;
        if (g_pal_sim_report.first_fail_line == 0U) {
            g_pal_sim_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    }
}

#define CHECK(cond, name) check((cond), (name), (uint32_t)__LINE__)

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
    cfg->ticks = 120U;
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

static void capture_tick_snap(pal_sim_tick_snap_t *dst, const pal_tick_metrics_t *src) {
    size_t i;
    dst->energy_sum = src->energy_sum;
    dst->cumulative_virtual_cost = src->cumulative_virtual_cost;
    dst->total_env_resources = src->total_env_resources;
    dst->median_energy_x2 = src->median_energy_x2;
    dst->tick = src->tick;
    dst->population = src->population;
    dst->births = src->births;
    dst->deaths = src->deaths;
    dst->deaths_by_energy = src->deaths_by_energy;
    dst->deaths_by_lifespan = src->deaths_by_lifespan;
    dst->genome_length_sum = src->genome_length_sum;
    dst->unique_genomes = src->unique_genomes;
    dst->max_lineage_depth = src->max_lineage_depth;
    dst->tick_virtual_cost = src->tick_virtual_cost;
    dst->resources_consumed_tick = src->resources_consumed_tick;
    dst->resources_replenished_tick = src->resources_replenished_tick;
    dst->memory_used_bytes = src->memory_used_bytes;
    dst->peak_memory_used_bytes_tick = src->peak_memory_used_bytes_tick;
    dst->memory_allocation_failures_cumulative = src->memory_allocation_failures_cumulative;
    dst->execution_budget_throttles_tick = src->execution_budget_throttles_tick;
    dst->instructions_attempted_tick = src->instructions_attempted_tick;
    dst->instructions_executed_tick = src->instructions_executed_tick;
    dst->instructions_blocked_by_budget_tick = src->instructions_blocked_by_budget_tick;
    dst->instructions_rejected_by_energy_tick = src->instructions_rejected_by_energy_tick;
    dst->reproduction_attempts_tick = src->reproduction_attempts_tick;
    dst->reproduction_successes_tick = src->reproduction_successes_tick;
    for (i = 0U; i < PAL_NUM_OPCODES; ++i) {
        dst->insn_counts[i] = src->instruction_counts[i];
        dst->throttled_counts[i] = src->throttled_instruction_counts_tick[i];
        dst->rejected_counts[i] = src->energy_rejected_instruction_counts_tick[i];
    }
    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        dst->repro_fail_counts[i] = src->reproduction_failures_by_reason_tick[i];
    }
}

static void capture_scenario(
    uint32_t idx,
    const pal_sim_t *sim,
    const pal_run_summary_t *rs,
    const pal_tick_metrics_t *hist,
    uint32_t hist_len
) {
    pal_sim_scen_snap_t *s = (pal_sim_scen_snap_t *)&g_pal_sim_report.scenarios[idx];
    size_t i;
    size_t n_cells;
    pal_tick_summary_t ts;

    s->rng_state = sim->rng.state;
    s->rng_inc = sim->rng.inc;
    s->cumulative_virtual_cost = rs->cumulative_virtual_execution_cost;
    s->total_resources_consumed = rs->total_resources_consumed;
    s->total_resources_replenished = rs->total_resources_replenished;

    s->shannon_diversity = 0.0;
    if (hist_len > 0U) {
        (void)pal_metrics_summarize_tick(&hist[hist_len - 1U], &ts);
        s->shannon_diversity = ts.shannon_diversity;
        s->final_unique_genomes = hist[hist_len - 1U].unique_genomes;
    } else {
        s->final_unique_genomes = 0U;
    }

    s->ticks_executed = rs->ticks_executed;
    s->has_extinct = rs->has_extinct;
    s->extinct_at_tick = rs->extinct_at_tick;
    s->final_population = rs->final_population;
    s->peak_population = rs->peak_population;
    s->total_births = rs->total_births;
    s->total_deaths = rs->total_deaths;
    s->total_mutations = rs->total_mutations;
    s->max_generation_reached = rs->max_generation_reached;
    s->max_lineage_depth = rs->max_lineage_depth;
    s->lineage_count = sim->lineage.count;
    s->peak_memory_used_bytes = rs->peak_memory_used_bytes;
    s->final_memory_used_bytes = rs->final_memory_used_bytes;
    s->total_memory_allocation_failures = rs->total_memory_allocation_failures;
    s->total_execution_budget_throttles = rs->total_execution_budget_throttles;
    s->total_instructions_attempted = rs->total_instructions_attempted;
    s->total_instructions_executed = rs->total_instructions_executed;
    s->total_instructions_blocked_by_budget = rs->total_instructions_blocked_by_budget;
    s->total_instructions_rejected_by_energy = rs->total_instructions_rejected_by_energy;
    s->total_reproduction_attempts = rs->total_reproduction_attempts;
    s->ticks_captured = (hist_len < PAL_SIM_MAX_SNAP_TICKS) ? hist_len : PAL_SIM_MAX_SNAP_TICKS;
    s->env_width = sim->env.config.width;
    s->env_height = sim->env.config.height;

    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        s->total_repro_fail_counts[i] = rs->total_reproduction_failures_by_reason[i];
    }

    n_cells = (size_t)sim->env.config.width * (size_t)sim->env.config.height;
    for (i = 0U; i < 100U; ++i) {
        s->cell_resources[i] = (i < n_cells) ? sim->env.cells[i].resources : 0;
    }

    for (i = 0U; i < (size_t)s->ticks_captured; ++i) {
        capture_tick_snap(&s->ticks[i], &hist[i]);
    }

    for (i = 0U; i < PAL_SIM_MAX_SNAP_ORGS; ++i) {
        pal_sim_org_snap_t *os = &s->living_orgs[i];
        size_t j;
        if (i < (size_t)sim->living_count) {
            const pal_organism_t *o = &sim->organisms[sim->living_slots[i]];
            const pal_genome_t *g = &sim->genomes[o->genome_slot];
            os->organism_id = o->organism_id;
            os->parent_id = o->parent_id;
            os->energy = o->energy;
            os->stored_resources = o->stored_resources;
            os->r_sense = o->r_sense;
            os->age = o->age;
            os->execution_count = o->execution_count;
            os->virtual_cost_total = o->virtual_cost_total;
            os->generation = o->generation;
            os->reproduction_count = o->reproduction_count;
            os->reproduction_attempts = o->reproduction_attempts;
            os->reproduction_failures = o->reproduction_failures;
            os->mutation_count = o->mutation_count;
            os->grid_x = o->grid_x;
            os->grid_y = o->grid_y;
            os->pc = o->pc;
            os->genome_len = g->length;
            os->inherited_mutation_count = o->inherited_mutation_count;
            os->alive = o->alive;
            os->permanently_halted = o->permanently_halted;
            for (j = 0U; j < 16U; ++j) {
                os->opcodes[j] = (j < (size_t)g->length) ? g->code[j].opcode : 0U;
                os->operands[j] = (j < (size_t)g->length) ? g->code[j].operand : 0;
            }
        } else {
            os->organism_id = 0;
            os->alive = 0U;
            os->genome_len = 0U;
        }
    }
}

static void run_unit_tests(void) {
    pal_sim_config_t cfg;
    pal_run_summary_t rs;
    pal_tick_metrics_t tm;
    pal_tick_summary_t ts;
    pal_run_float_summary_t fs;
    pal_genome_t g0;
    pal_status_t st;
    pal_prng_t r1, r2;
    uint16_t arr[5] = { 10U, 20U, 30U, 40U, 50U };
    uint16_t single[1] = { 99U };

    /* 1. Shuffle unit tests */
    pal_prng_seed(&r1, 42U);
    r2 = r1;
    CHECK(pal_prng_shuffle_u16(&r1, single, 1U) == PAL_OK &&
          r1.state == r2.state && r1.inc == r2.inc, "shuffle_len1_zero_draws");
    CHECK(pal_prng_shuffle_u16(&r1, arr, 5U) == PAL_OK &&
          (r1.state != r2.state), "shuffle_len5_advances_rng");

    /* 2. Newborn deferral + multi-birth + transient peak before parent death */
    {
        static const pal_instruction_t repro_suicide[2] = {
            { PAL_OP_REPRODUCE, 0 }, /* E=1 -> energy 29 -> repro cost 29 -> 0 -> parent dies! */
            { PAL_OP_WAIT,      0 }
        };
        pal_genome_t g_suicide;
        (void)pal_genome_init(&g_suicide, repro_suicide, 2U, 1U, 64U);
        pal_sim_config_default(&cfg);
        cfg.seed = UINT64_C(700);
        cfg.ticks = 2U;
        cfg.initial_population = 1U;
        cfg.initial_energy = 31; /* basal 1 -> 30; repro decode 1 -> 29; repro cost 29 -> 0 */
        cfg.max_energy = 40;
        cfg.max_lifespan = 20U;
        cfg.basal_metabolic_cost = 1;
        cfg.env.width = 4U;
        cfg.env.height = 4U;
        cfg.env.initial_cell_resources = 0;
        cfg.env.initial_resource_jitter = 0;
        cfg.env.replenish_rate = 0;
        cfg.reproduction.reproduction_energy_threshold = 29;
        cfg.reproduction.reproduction_energy_cost = 29;
        cfg.reproduction.offspring_initial_energy = 15;
        cfg.reproduction.min_reproduction_age = 0U;
        cfg.reproduction.mutation_rate_q32 = UINT64_C(0);
        (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 4096U);

        st = pal_sim_init(&g_sim, &cfg, &g_suicide, 1U);
        CHECK(st == PAL_OK, "transient_peak_init_ok");
        st = pal_sim_step(&g_sim, &tm);
        /* Init 1 org (len=2): 512 + 64 + 8 + 24 = 608 B. Transient 2 orgs (1 living + 1 child): 512 + 128 + 16 + 48 = 704 B. End (child only): 512 + 64 + 8 + 48 = 632 B. */
        CHECK(st == PAL_OK && tm.births == 1U && tm.deaths == 1U && tm.population == 1U &&
              tm.peak_memory_used_bytes_tick == 704U && tm.memory_used_bytes == 632U &&
              g_sim.organisms[g_sim.living_slots[0]].execution_count == 0U &&
              g_sim.organisms[g_sim.living_slots[0]].age == 0U,
              "child_then_parent_death_transient_peak_and_newborn_deferred");
        st = pal_sim_step(&g_sim, &tm);
        CHECK(st == PAL_OK && g_sim.organisms[g_sim.living_slots[0]].age == 1U &&
              g_sim.organisms[g_sim.living_slots[0]].execution_count > 0U,
              "newborn_executes_on_next_tick");
    }

    /* 3. Same-tick death frees cell immediately for neighbor, preserves living_slots count until compact */
    {
        static const pal_instruction_t mover[2] = {
            { PAL_OP_MOVE, 1 }, /* move E into (1,0) */
            { PAL_OP_WAIT, 0 }
        };
        pal_genome_t g_mv;
        (void)pal_genome_init(&g_mv, mover, 2U, 1U, 64U);
        pal_sim_config_default(&cfg);
        cfg.seed = UINT64_C(11);
        cfg.ticks = 1U;
        cfg.initial_population = 2U;
        cfg.initial_energy = 1; /* both starve on basal=1 -> first dies freeing cell! */
        cfg.basal_metabolic_cost = 1;
        cfg.env.width = 2U;
        cfg.env.height = 1U;
        cfg.env.initial_resource_jitter = 0;
        cfg.env.cell_capacity = 1U;
        cfg.env.max_population = 2U;
        st = pal_sim_init(&g_sim, &cfg, &g_mv, 1U);
        CHECK(st == PAL_OK, "starve_compact_init_ok");
        st = pal_sim_step(&g_sim, &tm);
        CHECK(st == PAL_OK && tm.deaths == 2U && tm.population == 0U &&
              pal_env_total_occupants(&g_sim.env) == 0U &&
              g_sim.org_arena.used_count == 0U && g_sim.genome_arena.used_count == 0U,
              "death_cleanup_compacts_slots_and_occupants");
    }

    /* 4. Slot reuse across >128 cumulative births (max_pop=12, fast repro & short lifespan) */
    {
        static const pal_instruction_t fast_repro[3] = {
            { PAL_OP_GATHER,     6 },
            { PAL_OP_METABOLIZE, 6 },
            { PAL_OP_REPRODUCE,  1 }
        };
        pal_genome_t g_fast;
        (void)pal_genome_init(&g_fast, fast_repro, 3U, 1U, 64U);
        pal_sim_config_default(&cfg);
        cfg.seed = UINT64_C(404);
        cfg.ticks = 60U;
        cfg.initial_population = 8U;
        cfg.initial_energy = 24;
        cfg.max_energy = 40;
        cfg.max_lifespan = 4U;
        cfg.env.width = 6U;
        cfg.env.height = 6U;
        cfg.env.initial_cell_resources = 20;
        cfg.env.initial_resource_jitter = 0;
        cfg.env.max_cell_resources = 24;
        cfg.env.replenish_rate = 10;
        cfg.env.cell_capacity = 3U;
        cfg.env.max_population = 12U;
        cfg.reproduction.reproduction_energy_threshold = 20;
        cfg.reproduction.reproduction_energy_cost = 10;
        cfg.reproduction.offspring_initial_energy = 22;
        cfg.reproduction.min_reproduction_age = 1U;
        cfg.reproduction.mutation_rate_q32 = UINT64_C(0);
        st = pal_sim_init(&g_sim, &cfg, &g_fast, 1U);
        CHECK(st == PAL_OK, "slot_reuse_init_ok");
        st = pal_sim_run(&g_sim, g_hist, 60U, &rs);
        CHECK(st == PAL_OK && rs.total_births > 128U && rs.lineage_nodes_recorded > 136U &&
              g_sim.org_arena.used_count == g_sim.living_count &&
              g_sim.genome_arena.used_count == g_sim.living_count,
              "slot_reuse_exceeds_128_births_cleanly");
        CHECK(pal_metrics_summarize_tick(&g_hist[59], &ts) == PAL_OK &&
              pal_metrics_summarize_run(&rs, g_hist, 60U, &fs) == PAL_OK &&
              fs.mean_lifespan_deceased > 0.0,
              "summary_helpers_compute_cleanly_outside_step");
    }

    /* 5. Lineage exhaustion stops cleanly without corrupting parent or advancing tick */
    {
        (void)pal_genome_init_default_forager(&g0);
        build_m12_base_cfg(&cfg, UINT64_C(20261215));
        cfg.ticks = 5U;
        st = pal_sim_init(&g_sim, &cfg, &g0, 1U);
        CHECK(st == PAL_OK, "lineage_cap_test_init_ok");
        /* Artificially set lineage count right at PAL_MAX_LINEAGE_NODES so next birth triggers PAL_ERR_CAPACITY */
        g_sim.lineage.count = PAL_MAX_LINEAGE_NODES;
        g_sim.ticks_executed = 0U;
        /* Age founders past min_reproduction_age=2 and give high energy so REPRODUCE tries admitting */
        {
            uint32_t k;
            for (k = 0U; k < g_sim.living_count; ++k) {
                pal_organism_t *o = &g_sim.organisms[g_sim.living_slots[k]];
                o->age = 3U;
                o->energy = 50;
            }
        }
        {
            uint32_t tick_before = g_sim.current_tick;
            uint32_t births_before = g_sim.total_births;
            st = pal_sim_step(&g_sim, &tm);
            CHECK(st == PAL_ERR_CAPACITY && g_sim.lineage_capacity_exhausted == 1U &&
                  g_sim.lineage_exhausted_tick == tick_before &&
                  g_sim.current_tick == tick_before && g_sim.total_births == births_before &&
                  g_sim.org_arena.used_count == g_sim.living_count,
                  "lineage_exhaustion_halts_cleanly_no_orphans");
            CHECK(pal_sim_step(&g_sim, &tm) == PAL_ERR_CAPACITY, "subsequent_step_rejected_after_exhaust");
        }
    }
}

static void run_differential_scenarios(void) {
    pal_sim_config_t cfg;
    pal_run_summary_t rs;
    pal_genome_t tmpls[2];
    pal_status_t st;

    (void)pal_genome_init_default_forager(&tmpls[0]);
    init_exploratory_mutator(&tmpls[1]);

    /* S0: 20 ticks mixed repro/death/tight mem (1200 B) + prefer_adjacent=1 */
    {
        static const pal_instruction_t adj_prog[6] = {
            { PAL_OP_SENSE,      0 },
            { PAL_OP_GATHER,     5 },
            { PAL_OP_METABOLIZE, 5 },
            { PAL_OP_REPRODUCE,  1 },
            { PAL_OP_MUTATE,     1 },
            { PAL_OP_WAIT,       0 }
        };
        pal_genome_t g_adj;
        (void)pal_genome_init(&g_adj, adj_prog, 6U, 1U, 64U);
        pal_sim_config_default(&cfg);
        cfg.seed = UINT64_C(999);
        cfg.ticks = 20U;
        cfg.initial_population = 4U;
        cfg.initial_energy = 26;
        cfg.max_energy = 50;
        cfg.max_lifespan = 12U;
        cfg.env.width = 4U;
        cfg.env.height = 4U;
        cfg.env.initial_cell_resources = 14;
        cfg.env.initial_resource_jitter = 3;
        cfg.env.max_cell_resources = 20;
        cfg.env.replenish_rate = 3;
        cfg.env.cell_capacity = 2U;
        cfg.env.max_population = 12U;
        cfg.reproduction.reproduction_energy_threshold = 24;
        cfg.reproduction.reproduction_energy_cost = 12;
        cfg.reproduction.offspring_initial_energy = 16;
        cfg.reproduction.min_reproduction_age = 1U;
        (void)pal_prob_thresh_from_ppm(150000U, &cfg.reproduction.mutation_rate_q32);
        (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 1600U);

        st = pal_sim_init(&g_sim, &cfg, &g_adj, 1U);
        CHECK(st == PAL_OK, "S0_init_ok");
        st = pal_sim_run(&g_sim, g_hist, cfg.ticks, &rs);
        CHECK(st == PAL_OK, "S0_run_ok");
        capture_scenario(0U, &g_sim, &rs, g_hist, rs.ticks_executed);
    }

    /* S1: Extinction under resource scarcity (15 ticks) */
    {
        pal_sim_config_default(&cfg);
        cfg.seed = UINT64_C(31415);
        cfg.ticks = 15U;
        cfg.initial_population = 6U;
        cfg.initial_energy = 12;
        cfg.max_energy = 40;
        cfg.max_lifespan = 40U;
        cfg.env.width = 4U;
        cfg.env.height = 4U;
        cfg.env.initial_cell_resources = 2;
        cfg.env.initial_resource_jitter = 0;
        cfg.env.max_cell_resources = 10;
        cfg.env.replenish_rate = 0;
        cfg.env.cell_capacity = 2U;
        cfg.env.max_population = 16U;

        st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
        CHECK(st == PAL_OK, "S1_init_ok");
        st = pal_sim_run(&g_sim, g_hist, cfg.ticks, &rs);
        CHECK(st == PAL_OK && rs.has_extinct == 1U && rs.final_population == 0U, "S1_extinct_ok");
        capture_scenario(1U, &g_sim, &rs, g_hist, rs.ticks_executed);
    }

    /* S2: Condition A (Software Reference, seed=20261215, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(20261215));
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S2_condA_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S2_condA_run_ok");
    capture_scenario(2U, &g_sim, &rs, g_hist, rs.ticks_executed);

    /* S3: Condition B (Memory-Constrained 8192 B, seed=20261215, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(20261215));
    (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 8192U);
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S3_condB_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S3_condB_run_ok");
    capture_scenario(3U, &g_sim, &rs, g_hist, rs.ticks_executed);

    /* S4: Condition C (Asymmetric Exec Budget=18/tick, seed=20261215, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(20261215));
    pal_exec_cost_profile_asymmetric(&cfg.execution_profile, 18U);
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S4_condC_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S4_condC_run_ok");
    capture_scenario(4U, &g_sim, &rs, g_hist, rs.ticks_executed);

    /* S5: Condition D (Combined 8192 B + Asym 18/tick, seed=20261215, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(20261215));
    (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 8192U);
    pal_exec_cost_profile_asymmetric(&cfg.execution_profile, 18U);
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S5_condD_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S5_condD_run_ok");
    capture_scenario(5U, &g_sim, &rs, g_hist, rs.ticks_executed);

    /* S6: Condition E (Uniform Cost=4/op, Budget=18/tick, seed=20261215, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(20261215));
    pal_exec_cost_profile_uniform_capped(&cfg.execution_profile, 4U, 18U);
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S6_condE_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S6_condE_run_ok");
    capture_scenario(6U, &g_sim, &rs, g_hist, rs.ticks_executed);

    /* S7: Multi-seed check (Condition D, seed=1001, 120t) */
    build_m12_base_cfg(&cfg, UINT64_C(1001));
    (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 8192U);
    pal_exec_cost_profile_asymmetric(&cfg.execution_profile, 18U);
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK, "S7_seed1001_condD_init_ok");
    st = pal_sim_run(&g_sim, g_hist, 120U, &rs);
    CHECK(st == PAL_OK && rs.ticks_executed == 120U, "S7_seed1001_condD_run_ok");
    capture_scenario(7U, &g_sim, &rs, g_hist, rs.ticks_executed);
}

int main(void) {
    g_pal_sim_report.magic = PAL_SIM_REPORT_MAGIC;
    g_pal_sim_report.tests_run = 0U;
    g_pal_sim_report.tests_passed = 0U;
    g_pal_sim_report.tests_failed = 0U;
    g_pal_sim_report.first_fail_line = 0U;
    g_pal_sim_report.struct_sizes[0] = (uint32_t)sizeof(pal_sim_config_t);
    g_pal_sim_report.struct_sizes[1] = (uint32_t)sizeof(pal_sim_t);
    g_pal_sim_report.struct_sizes[2] = (uint32_t)sizeof(pal_tick_metrics_t);
    g_pal_sim_report.struct_sizes[3] = (uint32_t)sizeof(pal_run_summary_t);

    emu_uart_puts("PALIMPSEST M2.1.3 Full Simulation & Conformance Tests\n");
    run_unit_tests();
    run_differential_scenarios();

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_sim_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_sim_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_sim_report.tests_failed == 0U) ? 0 : 1;
}
