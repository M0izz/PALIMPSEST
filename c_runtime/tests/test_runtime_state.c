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
#include "palimpsest/pal_simulation.h"
#include "emu_uart.h"

#define PAL_STATE_REPORT_MAGIC UINT32_C(0x50414C32) /* "PAL2" */
#define PAL_NUM_FIXTURES       4U
#define PAL_SNAP_MAX_CELLS     100U
#define PAL_SNAP_MAX_ORGS      16U
#define PAL_SNAP_MAX_GENOME    16U

typedef struct {
    int32_t  organism_id;
    int32_t  parent_id;
    int32_t  founder_id;
    int32_t  energy;
    int32_t  stored_resources;
    int32_t  r_sense;
    uint32_t age;
    uint32_t generation;
    uint16_t grid_x;
    uint16_t grid_y;
    uint16_t pc;
    uint16_t genome_len;
    uint8_t  alive;
    uint8_t  permanently_halted;
    uint8_t  opcodes[PAL_SNAP_MAX_GENOME];
    int8_t   operands[PAL_SNAP_MAX_GENOME];
    uint8_t  _pad[2];
} pal_org_snapshot_t;

typedef struct {
    uint16_t           width;
    uint16_t           height;
    uint32_t           organism_count;
    uint32_t           lineage_count;
    uint32_t           peak_memory_bytes;
    uint32_t           final_memory_bytes;
    uint32_t           _pad_rng;
    uint64_t           rng_state;
    uint64_t           rng_inc;
    int32_t            cell_resources[PAL_SNAP_MAX_CELLS];
    pal_org_snapshot_t organisms[PAL_SNAP_MAX_ORGS];
} pal_fixture_snapshot_t;

typedef struct {
    uint32_t magic;
    uint32_t tests_run;
    uint32_t tests_passed;
    uint32_t tests_failed;
    uint32_t first_fail_line;
    uint32_t struct_sizes[8];
    uint32_t org_offsets[6];
    uint32_t invalid_e1_status;
    uint32_t invalid_e2_status;
    uint32_t invalid_e2_failures;
    uint32_t _pad_q[2];
    pal_fixture_snapshot_t fixtures[PAL_NUM_FIXTURES];
} pal_state_report_t;

static pal_sim_t g_sim;
static pal_environment_t g_test_env;
static pal_lineage_tracker_t g_test_lineage;
volatile pal_state_report_t g_pal_state_report;

static void record_check(bool cond, uint32_t line, const char *name) {
    g_pal_state_report.tests_run += 1U;
    if (cond) {
        g_pal_state_report.tests_passed += 1U;
        emu_uart_puts("PASS ");
    } else {
        g_pal_state_report.tests_failed += 1U;
        if (g_pal_state_report.first_fail_line == 0U) {
            g_pal_state_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
    }
    emu_uart_puts(name);
    emu_uart_puts("\n");
}

#define CHECK(cond, name) record_check((cond), (uint32_t)__LINE__, (name))

static void test_environment_unit(void) {
    pal_env_config_t cfg;
    pal_prng_t rng_zero;
    pal_prng_t rng_jitter;
    uint64_t saved_state;
    uint16_t rx = 0U;
    uint16_t ry = 0U;
    bool valid = false;
    const pal_cell_t *c;

    /* Zero jitter must NOT advance PRNG state */
    pal_env_config_default(&cfg);
    cfg.width = 3U;
    cfg.height = 2U;
    cfg.cell_capacity = 1U;
    cfg.initial_cell_resources = 10;
    cfg.initial_resource_jitter = 0;
    cfg.max_cell_resources = 20;

    pal_prng_seed(&rng_zero, UINT64_C(555));
    saved_state = rng_zero.state;
    CHECK(pal_env_init(&g_test_env, &cfg, &rng_zero) == PAL_OK, "env_init_zero_jitter");
    CHECK(rng_zero.state == saved_state, "env_zero_jitter_preserves_rng");
    CHECK(pal_env_total_resources(&g_test_env) == UINT64_C(60), "env_zero_jitter_total_60");

    /* Boundaries & cell capacity */
    CHECK(pal_env_in_bounds(&g_test_env, 0, 0) && pal_env_in_bounds(&g_test_env, 2, 1), "env_bounds_inside");
    CHECK(!pal_env_in_bounds(&g_test_env, -1, 0) && !pal_env_in_bounds(&g_test_env, 3, 1), "env_bounds_outside");
    CHECK(pal_env_add_occupant(&g_test_env, 1, 0U, 0U, 0U) == PAL_OK, "env_add_occ_1");
    CHECK(pal_env_add_occupant(&g_test_env, 2, 1U, 0U, 0U) == PAL_ERR_CAPACITY, "env_cell_full_rejected");
    CHECK(pal_env_total_occupants(&g_test_env) == 1U, "env_total_occ_1");
    CHECK(pal_env_remove_occupant(&g_test_env, 1, 0U, 0U) == PAL_OK, "env_remove_occ_1");
    CHECK(pal_env_total_occupants(&g_test_env) == 0U, "env_total_occ_0");

    /* Toroidal resolution */
    g_test_env.config.toroidal = 1U;
    CHECK(pal_env_resolve_coords(&g_test_env, -1, 2, &rx, &ry, &valid) == PAL_OK && valid && rx == 2U && ry == 0U, "env_toroidal_wrap");

    /* Resource clamping with extreme jitter */
    cfg.initial_cell_resources = 2;
    cfg.initial_resource_jitter = 10;
    cfg.max_cell_resources = 5;
    pal_prng_seed(&rng_jitter, UINT64_C(77));
    CHECK(pal_env_init(&g_test_env, &cfg, &rng_jitter) == PAL_OK, "env_init_clamped_jitter");
    c = pal_env_cell_at_const(&g_test_env, 0U, 0U);
    CHECK(c != NULL && c->resources >= 0 && c->resources <= 5, "env_jitter_clamped_range");
}

static void test_lineage_unit(void) {
    pal_organism_t org;
    int32_t out_ids[8];
    size_t out_n = 0U;
    uint32_t i;

    pal_lineage_init(&g_test_lineage);

    /* Root founders 1 & 2 */
    CHECK(pal_organism_init_founder(&org, 1, 0U, 20, 50, 50U, 0U, 0U) == PAL_OK, "org_init_f1");
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_OK, "lineage_rec_f1");
    CHECK(pal_organism_init_founder(&org, 2, 1U, 20, 50, 50U, 1U, 0U) == PAL_OK, "org_init_f2");
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_OK, "lineage_rec_f2");

    /* Two children of parent 1 (tests first_child / last_child / next_sibling ordering) */
    org.organism_id = 3; org.parent_id = 1; org.generation = 1U; org.birth_tick = 2U;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_OK, "lineage_rec_c1");
    org.organism_id = 4; org.parent_id = 1; org.generation = 1U; org.birth_tick = 4U;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_OK, "lineage_rec_c2");

    /* Grandchild of child 3 -> ancestor chain [3, 1] */
    org.organism_id = 5; org.parent_id = 3; org.generation = 2U; org.birth_tick = 6U;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_OK, "lineage_rec_gc");

    CHECK(pal_lineage_max_depth(&g_test_lineage) == 2U, "lineage_max_depth_2");
    CHECK(pal_lineage_get_children(&g_test_lineage, 1, out_ids, 8U, &out_n) == PAL_OK && out_n == 2U && out_ids[0] == 3 && out_ids[1] == 4, "lineage_children_order");
    CHECK(pal_lineage_get_ancestors(&g_test_lineage, 5, out_ids, 8U, &out_n) == PAL_OK && out_n == 2U && out_ids[0] == 3 && out_ids[1] == 1, "lineage_ancestors_chain");
    CHECK(pal_lineage_find_node(&g_test_lineage, 5)->founder_id == 1, "lineage_founder_inherited");

    /* Error cases: duplicate ID, missing parent, invalid lookup, capacity exhaustion */
    org.organism_id = 5; org.parent_id = 1;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_ERR_INVALID_ARG, "lineage_dup_id_rejected");
    org.organism_id = 6; org.parent_id = 999;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_ERR_OUT_OF_BOUNDS, "lineage_missing_parent_rejected");
    CHECK(pal_lineage_find_node(&g_test_lineage, 999) == NULL, "lineage_invalid_find_null");

    /* Fill remaining capacity cleanly up to PAL_MAX_LINEAGE_NODES, then verify exhaustion */
    for (i = g_test_lineage.count; i < PAL_MAX_LINEAGE_NODES; ++i) {
        int32_t next_id = (int32_t)(i + 1U);
        org.organism_id = next_id;
        org.parent_id = 2;
        org.generation = 1U;
        if (pal_lineage_record_organism(&g_test_lineage, &org, 8U) != PAL_OK) {
            break;
        }
    }
    CHECK(g_test_lineage.count == PAL_MAX_LINEAGE_NODES, "lineage_filled_to_capacity");
    org.organism_id = (int32_t)(PAL_MAX_LINEAGE_NODES + 1U);
    org.parent_id = 2;
    CHECK(pal_lineage_record_organism(&g_test_lineage, &org, 8U) == PAL_ERR_CAPACITY, "lineage_capacity_exhausted_cleanly");
}

static void capture_fixture(uint32_t idx, const pal_sim_t *sim) {
    volatile pal_fixture_snapshot_t *dst = &g_pal_state_report.fixtures[idx];
    uint16_t y;
    uint16_t x;
    uint32_t i;

    dst->width = sim->env.config.width;
    dst->height = sim->env.config.height;
    dst->organism_count = sim->living_count;
    dst->lineage_count = sim->lineage.count;
    dst->peak_memory_bytes = sim->peak_memory_used_bytes;
    dst->final_memory_bytes = sim->final_memory_used_bytes;
    dst->rng_state = sim->rng.state;
    dst->rng_inc = sim->rng.inc;

    for (y = 0U; y < sim->env.config.height; ++y) {
        for (x = 0U; x < sim->env.config.width; ++x) {
            size_t cidx = (size_t)y * (size_t)sim->env.config.width + (size_t)x;
            if (cidx < PAL_SNAP_MAX_CELLS) {
                dst->cell_resources[cidx] = pal_env_cell_at_const(&sim->env, x, y)->resources;
            }
        }
    }

    for (i = 0U; i < sim->living_count && i < PAL_SNAP_MAX_ORGS; ++i) {
        uint16_t slot = sim->living_slots[i];
        const pal_organism_t *org = &sim->organisms[slot];
        const pal_genome_t *gen = &sim->genomes[org->genome_slot];
        const pal_lineage_node_t *ln = pal_lineage_find_node(&sim->lineage, org->organism_id);
        volatile pal_org_snapshot_t *od = &dst->organisms[i];
        uint16_t j;

        od->organism_id = org->organism_id;
        od->parent_id = org->parent_id;
        od->founder_id = (ln != NULL) ? ln->founder_id : 0;
        od->energy = org->energy;
        od->stored_resources = org->stored_resources;
        od->r_sense = org->r_sense;
        od->age = org->age;
        od->generation = org->generation;
        od->grid_x = org->grid_x;
        od->grid_y = org->grid_y;
        od->pc = org->pc;
        od->genome_len = gen->length;
        od->alive = org->alive;
        od->permanently_halted = org->permanently_halted;
        for (j = 0U; j < gen->length && j < PAL_SNAP_MAX_GENOME; ++j) {
            od->opcodes[j] = gen->code[j].opcode;
            od->operands[j] = gen->code[j].operand;
        }
    }
}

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

static void run_cross_language_fixtures(void) {
    pal_sim_config_t cfg;
    pal_genome_t tmpls[2];
    pal_status_t st;

    (void)pal_genome_init_default_forager(&tmpls[0]);
    init_exploratory_mutator(&tmpls[1]);

    /* Fixture A: zero resource jitter, 1 founder */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(101);
    cfg.initial_population = 1U;
    cfg.initial_energy = 24;
    cfg.max_energy = 60;
    cfg.env.width = 4U;
    cfg.env.height = 4U;
    cfg.env.initial_cell_resources = 10;
    cfg.env.initial_resource_jitter = 0;
    cfg.env.max_cell_resources = 20;
    cfg.env.cell_capacity = 3U;
    cfg.env.max_population = 8U;
    st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
    CHECK(st == PAL_OK && g_sim.initialized == 1U, "fixture_A_init_ok");
    capture_fixture(0U, &g_sim);

    /* Fixture B: baseline M1.1 geometry/jitter with 16 founders alternating 2 genomes */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(20261215);
    cfg.ticks = 120U;
    cfg.initial_population = 16U;
    cfg.initial_energy = 24;
    cfg.max_energy = 64;
    cfg.max_lifespan = 60U;
    cfg.env.width = 10U;
    cfg.env.height = 10U;
    cfg.env.initial_cell_resources = 14;
    cfg.env.initial_resource_jitter = 4;
    cfg.env.max_cell_resources = 24;
    cfg.env.cell_capacity = 3U;
    cfg.env.max_population = 64U;
    st = pal_sim_init(&g_sim, &cfg, tmpls, 2U);
    CHECK(st == PAL_OK && g_sim.initialized == 1U, "fixture_B_init_ok");
    capture_fixture(1U, &g_sim);

    /* Fixture C: small 3x2 grid with cell_capacity=1, 6 founders filling every cell */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(77);
    cfg.initial_population = 6U;
    cfg.initial_energy = 18;
    cfg.max_energy = 40;
    cfg.env.width = 3U;
    cfg.env.height = 2U;
    cfg.env.initial_cell_resources = 8;
    cfg.env.initial_resource_jitter = 2;
    cfg.env.max_cell_resources = 15;
    cfg.env.cell_capacity = 1U;
    cfg.env.max_population = 6U;
    st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
    CHECK(st == PAL_OK && g_sim.initialized == 1U && pal_env_total_occupants(&g_sim.env) == 6U, "fixture_C_init_ok");
    capture_fixture(2U, &g_sim);

    /* Fixture D: founder placement + tight memory budget (1250 B -> fits 6 founders = 1232 B) */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(303);
    cfg.initial_population = 6U;
    cfg.initial_energy = 20;
    cfg.max_energy = 50;
    cfg.env.width = 4U;
    cfg.env.height = 4U;
    cfg.env.initial_cell_resources = 12;
    cfg.env.initial_resource_jitter = 3;
    cfg.env.max_cell_resources = 24;
    cfg.env.cell_capacity = 2U;
    cfg.env.max_population = 10U;
    (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 1250U);
    st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
    CHECK(st == PAL_OK && g_sim.initialized == 1U && g_sim.final_memory_used_bytes == 1232U, "fixture_D_init_ok");
    capture_fixture(3U, &g_sim);

    /* Fixture E1: invalid capacity (4x4 cell_cap=1 -> 16 max spaces, init_pop=17 must fail cleanly) */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(9);
    cfg.initial_population = 17U;
    cfg.env.width = 4U;
    cfg.env.height = 4U;
    cfg.env.cell_capacity = 1U;
    cfg.env.max_population = 20U;
    st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
    g_pal_state_report.invalid_e1_status = (uint32_t)st;
    CHECK(st == PAL_ERR_CAPACITY && g_sim.initialized == 0U && g_sim.living_count == 0U &&
          g_sim.lineage.count == 0U && pal_env_total_occupants(&g_sim.env) == 0U,
          "fixture_E1_no_partial_state");

    /* Fixture E2: memory budget too small for 16 founders (budget=1000 B must fail cleanly) */
    pal_sim_config_default(&cfg);
    cfg.seed = UINT64_C(9);
    cfg.initial_population = 16U;
    cfg.env.width = 4U;
    cfg.env.height = 4U;
    cfg.env.cell_capacity = 2U;
    cfg.env.max_population = 32U;
    (void)pal_mem_budget_config_default(&cfg.memory_budget, true, 1000U);
    st = pal_sim_init(&g_sim, &cfg, &tmpls[0], 1U);
    g_pal_state_report.invalid_e2_status = (uint32_t)st;
    g_pal_state_report.invalid_e2_failures = g_sim.init_alloc_failures;
    CHECK(st == PAL_ERR_MEMORY_BUDGET && g_sim.initialized == 0U && g_sim.living_count == 0U &&
          g_sim.lineage.count == 0U && pal_env_total_occupants(&g_sim.env) == 0U &&
          g_sim.init_alloc_failures == 1U,
          "fixture_E2_no_partial_state");
}

int main(void) {
    g_pal_state_report.magic = PAL_STATE_REPORT_MAGIC;
    g_pal_state_report.tests_run = 0U;
    g_pal_state_report.tests_passed = 0U;
    g_pal_state_report.tests_failed = 0U;
    g_pal_state_report.first_fail_line = 0U;

    g_pal_state_report.struct_sizes[0] = (uint32_t)sizeof(pal_env_config_t);
    g_pal_state_report.struct_sizes[1] = (uint32_t)sizeof(pal_cell_t);
    g_pal_state_report.struct_sizes[2] = (uint32_t)sizeof(pal_environment_t);
    g_pal_state_report.struct_sizes[3] = (uint32_t)sizeof(pal_organism_t);
    g_pal_state_report.struct_sizes[4] = (uint32_t)sizeof(pal_lineage_node_t);
    g_pal_state_report.struct_sizes[5] = (uint32_t)sizeof(pal_lineage_tracker_t);
    g_pal_state_report.struct_sizes[6] = (uint32_t)sizeof(pal_sim_config_t);
    g_pal_state_report.struct_sizes[7] = (uint32_t)sizeof(pal_sim_t);

    g_pal_state_report.org_offsets[0] = (uint32_t)offsetof(pal_organism_t, organism_id);
    g_pal_state_report.org_offsets[1] = (uint32_t)offsetof(pal_organism_t, energy);
    g_pal_state_report.org_offsets[2] = (uint32_t)offsetof(pal_organism_t, grid_x);
    g_pal_state_report.org_offsets[3] = (uint32_t)offsetof(pal_organism_t, genome_slot);
    g_pal_state_report.org_offsets[4] = (uint32_t)offsetof(pal_organism_t, alive);
    g_pal_state_report.org_offsets[5] = (uint32_t)offsetof(pal_sim_t, lineage);

    emu_uart_puts("PALIMPSEST M2.1.0 C99 State & Init Conformance Tests\n");
    test_environment_unit();
    test_lineage_unit();
    run_cross_language_fixtures();

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_state_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_state_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_state_report.tests_failed == 0U) ? 0 : 1;
}
