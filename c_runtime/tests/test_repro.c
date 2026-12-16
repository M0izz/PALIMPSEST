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
#include "emu_uart.h"

#define PAL_REPRO_REPORT_MAGIC UINT32_C(0x50414C35) /* "PAL5" */
#define PAL_REPRO_NUM_FIXTURES 10U

typedef struct {
    int32_t  parent_energy;
    int32_t  child_energy;
    int32_t  child_id;
    int32_t  next_organism_id;
    uint32_t parent_repro_attempts;
    uint32_t parent_repro_failures;
    uint32_t parent_repro_count;
    uint32_t parent_gen;
    uint32_t child_gen;
    uint32_t child_mut_cnt;
    uint32_t lineage_count;
    uint32_t mem_alloc_failures;
    uint32_t peak_mem_observed;
    uint32_t cell_occ_count_at_target;
    uint64_t rng_state;
    uint64_t rng_inc;
    uint16_t parent_x;
    uint16_t parent_y;
    uint16_t child_x;
    uint16_t child_y;
    uint16_t child_glen;
    uint16_t child_inherited_muts;
    uint8_t  spawned;
    uint8_t  failed;
    uint8_t  fail_reason;
    uint8_t  parent_reproduced_this_tick;
    uint8_t  child_opcodes[16];
    int8_t   child_operands[16];
    uint32_t fail_reason_counts[PAL_NUM_REPRO_FAIL_REASONS];
    uint8_t  _pad[4];
} pal_repro_snap_t;

typedef struct {
    uint32_t         magic;
    uint32_t         tests_run;
    uint32_t         tests_passed;
    uint32_t         tests_failed;
    uint32_t         first_fail_line;
    uint32_t         struct_sizes[4];
    uint32_t         err_capacity_lineage;
    uint32_t         err_capacity_arena;
    uint32_t         err_bad_cfg;
    pal_repro_snap_t fixtures[PAL_REPRO_NUM_FIXTURES];
} pal_repro_report_t;

volatile pal_repro_report_t g_pal_repro_report;

typedef struct {
    pal_organism_t        organisms[PAL_MAX_POPULATION];
    uint8_t               org_in_use[PAL_MAX_POPULATION];
    pal_slot_arena_t      org_arena;
    pal_genome_t          genomes[PAL_MAX_POPULATION];
    uint8_t               genome_in_use[PAL_MAX_POPULATION];
    pal_slot_arena_t      genome_arena;
    pal_environment_t     env;
    pal_lineage_tracker_t lineage;
    pal_mem_accountant_t  acct;
    int32_t               next_oid;
    uint32_t              peak_mem;
    uint32_t              fail_counts[PAL_NUM_REPRO_FAIL_REASONS];
} repro_harness_t;

static repro_harness_t g_h;

static void check(bool cond, const char *name, uint32_t line) {
    g_pal_repro_report.tests_run++;
    if (cond) {
        g_pal_repro_report.tests_passed++;
        emu_uart_puts("PASS ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    } else {
        g_pal_repro_report.tests_failed++;
        if (g_pal_repro_report.first_fail_line == 0U) {
            g_pal_repro_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    }
}

#define CHECK(cond, name) check((cond), (name), (uint32_t)__LINE__)

static void init_harness(uint64_t seed, bool toroidal, uint16_t cell_cap, uint16_t max_pop, bool mem_cap, uint32_t budget) {
    pal_env_config_t ecfg;
    pal_prng_t rng;
    size_t i;

    pal_prng_seed(&rng, seed);
    pal_env_config_default(&ecfg);
    ecfg.width = 4U;
    ecfg.height = 4U;
    ecfg.initial_cell_resources = 10;
    ecfg.initial_resource_jitter = 0;
    ecfg.max_cell_resources = 20;
    ecfg.cell_capacity = cell_cap;
    ecfg.max_population = max_pop;
    ecfg.toroidal = toroidal ? 1U : 0U;
    (void)pal_env_init(&g_h.env, &ecfg, &rng);

    (void)pal_slot_arena_init(&g_h.org_arena, g_h.organisms, g_h.org_in_use, PAL_MAX_POPULATION, (uint32_t)sizeof(pal_organism_t));
    (void)pal_slot_arena_init(&g_h.genome_arena, g_h.genomes, g_h.genome_in_use, PAL_MAX_POPULATION, (uint32_t)sizeof(pal_genome_t));
    pal_lineage_init(&g_h.lineage);
    {
        pal_mem_budget_config_t mcfg;
        (void)pal_mem_budget_config_default(&mcfg, mem_cap, budget);
        (void)pal_mem_accountant_init(&g_h.acct, &mcfg);
    }
    g_h.next_oid = 1;
    g_h.peak_mem = 0U;
    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        g_h.fail_counts[i] = 0U;
    }
}

static uint32_t spawn_manual_org(
    int32_t energy,
    int32_t max_energy,
    uint32_t age,
    uint16_t x,
    uint16_t y,
    const pal_genome_t *tmpl
) {
    uint32_t os = 0U;
    uint32_t gs = 0U;
    void *op = NULL;
    void *gp = NULL;
    pal_organism_t *o;

    (void)pal_slot_arena_alloc(&g_h.org_arena, &os, &op);
    (void)pal_slot_arena_alloc(&g_h.genome_arena, &gs, &gp);
    (void)pal_genome_copy(&g_h.genomes[gs], tmpl);
    o = &g_h.organisms[os];
    (void)pal_organism_init_founder(o, g_h.next_oid++, (uint16_t)gs, energy, max_energy, 60U, x, y);
    o->age = age;
    (void)pal_env_add_occupant(&g_h.env, o->organism_id, (uint16_t)os, x, y);
    (void)pal_lineage_record_organism(&g_h.lineage, o, tmpl->length);
    return os;
}

static uint32_t current_living_inst_sum(void) {
    uint32_t i;
    uint32_t sum = 0U;
    for (i = 0U; i < PAL_MAX_POPULATION; ++i) {
        if (g_h.org_in_use[i] != 0U && g_h.organisms[i].alive != 0U) {
            sum += (uint32_t)g_h.genomes[g_h.organisms[i].genome_slot].length;
        }
    }
    return sum;
}

static uint32_t current_living_count(void) {
    uint32_t i;
    uint32_t cnt = 0U;
    for (i = 0U; i < PAL_MAX_POPULATION; ++i) {
        if (g_h.org_in_use[i] != 0U && g_h.organisms[i].alive != 0U) {
            cnt += 1U;
        }
    }
    return cnt;
}

static bool h_mem_check(uint16_t child_len, void *user_ctx) {
    bool allowed = false;
    (void)user_ctx;
    (void)pal_mem_accountant_can_allocate_child(
        &g_h.acct,
        current_living_count(),
        current_living_inst_sum(),
        g_h.lineage.count,
        (uint32_t)child_len,
        &allowed
    );
    return allowed;
}

static void h_on_mem_fail(void *user_ctx) {
    (void)user_ctx;
    pal_mem_accountant_record_failure(&g_h.acct);
}

static void h_on_mem_alloc(uint16_t child_len, void *user_ctx) {
    pal_mem_snapshot_t snap;
    (void)user_ctx;
    (void)pal_mem_accountant_snapshot(
        &g_h.acct,
        current_living_count() + 1U,
        current_living_inst_sum() + (uint32_t)child_len,
        g_h.lineage.count + 1U,
        &snap
    );
    if (snap.total_used_bytes > g_h.peak_mem) {
        g_h.peak_mem = snap.total_used_bytes;
    }
}

static void capture_snap(
    uint32_t idx,
    const pal_organism_t *parent,
    const pal_repro_result_t *res,
    const pal_prng_t *rng
) {
    pal_repro_snap_t *s = (pal_repro_snap_t *)&g_pal_repro_report.fixtures[idx];
    size_t i;
    uint16_t tx = res->spawned ? res->child_x : parent->grid_x;
    uint16_t ty = res->spawned ? res->child_y : parent->grid_y;
    const pal_cell_t *cell = pal_env_cell_at_const(&g_h.env, tx, ty);

    s->parent_energy = parent->energy;
    s->child_energy = (res->spawned != 0U) ? g_h.organisms[res->child_org_slot].energy : 0;
    s->child_id = res->child_id;
    s->next_organism_id = g_h.next_oid;
    s->parent_repro_attempts = parent->reproduction_attempts;
    s->parent_repro_failures = parent->reproduction_failures;
    s->parent_repro_count = parent->reproduction_count;
    s->parent_gen = parent->generation;
    s->child_gen = (res->spawned != 0U) ? g_h.organisms[res->child_org_slot].generation : 0U;
    s->child_mut_cnt = (res->spawned != 0U) ? g_h.organisms[res->child_org_slot].mutation_count : 0U;
    s->lineage_count = g_h.lineage.count;
    s->mem_alloc_failures = g_h.acct.allocation_failures;
    s->peak_mem_observed = g_h.peak_mem;
    s->cell_occ_count_at_target = (cell != NULL) ? (uint32_t)cell->occupant_count : 0U;
    s->rng_state = rng->state;
    s->rng_inc = rng->inc;
    s->parent_x = parent->grid_x;
    s->parent_y = parent->grid_y;
    s->child_x = res->child_x;
    s->child_y = res->child_y;
    s->child_glen = (res->spawned != 0U) ? g_h.genomes[res->child_genome_slot].length : 0U;
    s->child_inherited_muts = (res->spawned != 0U) ? g_h.organisms[res->child_org_slot].inherited_mutation_count : 0U;
    s->spawned = res->spawned;
    s->failed = res->failed;
    s->fail_reason = res->fail_reason;
    s->parent_reproduced_this_tick = parent->reproduced_this_tick;
    for (i = 0U; i < 16U; ++i) {
        if (res->spawned != 0U && i < (size_t)s->child_glen) {
            s->child_opcodes[i] = g_h.genomes[res->child_genome_slot].code[i].opcode;
            s->child_operands[i] = g_h.genomes[res->child_genome_slot].code[i].operand;
        } else {
            s->child_opcodes[i] = 0U;
            s->child_operands[i] = 0;
        }
    }
    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        s->fail_reason_counts[i] = g_h.fail_counts[i];
    }
}

typedef struct {
    uint32_t cb_count;
} test_mut_cb_ctx_t;

static void h_mut_cb(const pal_mutation_event_t *ev, void *user_ctx) {
    test_mut_cb_ctx_t *mctx = (test_mut_cb_ctx_t *)user_ctx;
    if (ev != NULL && mctx != NULL) {
        mctx->cb_count += 1U;
    }
}

static pal_status_t call_repro(
    const pal_repro_config_t *rcfg,
    uint32_t pslot,
    pal_prng_t *rng,
    uint32_t cur_pop,
    uint32_t tick,
    uint8_t prefer_adj,
    bool use_mem_hooks,
    pal_mutation_event_buf_t *ebuf,
    pal_repro_result_t *out_res
) {
    pal_repro_runtime_t rt;
    pal_repro_hooks_t hooks;

    rt.org_arena = &g_h.org_arena;
    rt.genome_arena = &g_h.genome_arena;
    rt.organisms = g_h.organisms;
    rt.genomes = g_h.genomes;
    rt.lineage = &g_h.lineage;
    rt.next_organism_id = &g_h.next_oid;
    rt.failure_reason_counts = g_h.fail_counts;
    rt.pending_lineage_births = 0U;
    rt.defer_lineage_record = 0U;
    rt._pad[0] = 0U;
    rt._pad[1] = 0U;
    rt._pad[2] = 0U;

    hooks.memory_check_fn = use_mem_hooks ? h_mem_check : NULL;
    hooks.on_mem_fail_fn = use_mem_hooks ? h_on_mem_fail : NULL;
    hooks.on_mem_allocated_fn = h_on_mem_alloc;
    hooks.structural_check_fn = NULL;
    hooks.mutation_events = ebuf;
    hooks.mutation_cb = NULL;
    hooks.user_ctx = NULL;

    return pal_repro_attempt(
        rcfg,
        &g_h.organisms[pslot],
        &g_h.genomes[g_h.organisms[pslot].genome_slot],
        &g_h.env,
        rng,
        cur_pop,
        tick,
        prefer_adj,
        &rt,
        &hooks,
        out_res
    );
}

static void run_unit_and_structural_tests(void) {
    pal_repro_config_t rcfg;
    pal_repro_result_t res;
    pal_genome_t g0;
    pal_prng_t rng;
    pal_status_t st;
    uint32_t ps;
    int32_t ids[8];
    size_t n_ch = 0U;
    pal_lineage_node_t *pnode;

    g_pal_repro_report.struct_sizes[0] = (uint32_t)sizeof(pal_repro_config_t);
    g_pal_repro_report.struct_sizes[1] = (uint32_t)sizeof(pal_repro_hooks_t);
    g_pal_repro_report.struct_sizes[2] = (uint32_t)sizeof(pal_repro_runtime_t);
    g_pal_repro_report.struct_sizes[3] = (uint32_t)sizeof(pal_repro_result_t);

    CHECK(sizeof(pal_repro_config_t) == 32U, "sizeof_repro_config_32");
    CHECK(sizeof(pal_repro_result_t) == 32U, "sizeof_repro_result_32");

    /* Invalid config rejection */
    pal_repro_config_default(&rcfg);
    rcfg.reproduction_energy_cost = rcfg.reproduction_energy_threshold + 1;
    st = pal_repro_config_validate(&rcfg);
    g_pal_repro_report.err_bad_cfg = (uint32_t)st;
    CHECK(st == PAL_ERR_INVALID_ARG, "invalid_cost_gt_threshold");

    /* Structural test 1: lineage exhaustion caught cleanly BEFORE Commit */
    (void)pal_genome_init_default_forager(&g0);
    init_harness(42U, false, 3U, 64U, false, 0U);
    ps = spawn_manual_org(40, 64, 5U, 1U, 1U, &g0);
    pal_repro_config_default(&rcfg);
    pal_prng_seed(&rng, 77U);
    g_h.lineage.count = PAL_MAX_LINEAGE_NODES;
    {
        uint64_t rng_before_s = rng.state;
        uint64_t rng_before_i = rng.inc;
        int32_t oid_before = g_h.next_oid;
        int32_t e_before = g_h.organisms[ps].energy;
        rcfg.mutation_rate_q32 = UINT64_C(0);
        st = call_repro(&rcfg, ps, &rng, 1U, 3U, 0U, false, NULL, &res);
        g_pal_repro_report.err_capacity_lineage = (uint32_t)st;
        CHECK(st == PAL_ERR_CAPACITY, "lineage_full_returns_capacity");
        CHECK(g_h.next_oid == oid_before && g_h.organisms[ps].energy == e_before &&
              g_h.organisms[ps].reproduction_count == 0U && g_h.organisms[ps].reproduced_this_tick == 0U &&
              g_h.org_arena.used_count == 1U && pal_env_total_occupants(&g_h.env) == 1U &&
              rng.state == rng_before_s && rng.inc == rng_before_i,
              "lineage_full_no_commit_side_effects");
    }

    /* Structural test 2: org_arena exhausted -> PAL_ERR_CAPACITY with zero side effects */
    init_harness(42U, false, 3U, 64U, false, 0U);
    ps = spawn_manual_org(40, 64, 5U, 1U, 1U, &g0);
    g_h.org_arena.used_count = g_h.org_arena.capacity;
    pal_repro_config_default(&rcfg);
    rcfg.mutation_rate_q32 = UINT64_C(0);
    pal_prng_seed(&rng, 77U);
    {
        int32_t oid_before = g_h.next_oid;
        int32_t e_before = g_h.organisms[ps].energy;
        st = call_repro(&rcfg, ps, &rng, 1U, 3U, 0U, false, NULL, &res);
        g_pal_repro_report.err_capacity_arena = (uint32_t)st;
        CHECK(st == PAL_ERR_CAPACITY, "arena_full_returns_capacity");
        CHECK(g_h.next_oid == oid_before && g_h.organisms[ps].energy == e_before &&
              pal_env_total_occupants(&g_h.env) == 1U && g_h.lineage.count == 1U,
              "arena_full_no_commit_side_effects");
    }

    /* Structural test 3: multiple siblings + pal_lineage_record_death */
    init_harness(99U, false, 4U, 16U, false, 0U);
    ps = spawn_manual_org(60, 64, 5U, 1U, 1U, &g0);
    pal_repro_config_default(&rcfg);
    rcfg.reproduction_energy_threshold = 28;
    rcfg.reproduction_energy_cost = 14;
    rcfg.mutation_rate_q32 = UINT64_C(0);
    pal_prng_seed(&rng, 123U);
    st = call_repro(&rcfg, ps, &rng, 1U, 4U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.spawned == 1U && res.child_id == 2, "sibling_1_ok");
    g_h.organisms[ps].reproduced_this_tick = 0U;
    st = call_repro(&rcfg, ps, &rng, 2U, 5U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.spawned == 1U && res.child_id == 3, "sibling_2_ok");
    CHECK(pal_lineage_get_children(&g_h.lineage, 1, ids, 8U, &n_ch) == PAL_OK &&
          n_ch == 2U && ids[0] == 2 && ids[1] == 3, "sibling_links_exact");
    g_h.organisms[res.child_org_slot].alive = 0U;
    g_h.organisms[res.child_org_slot].death_tick = 7U;
    g_h.organisms[res.child_org_slot].death_cause = (uint8_t)PAL_DEATH_ENERGY_EXHAUSTED;
    st = pal_lineage_record_death(&g_h.lineage, &g_h.organisms[res.child_org_slot]);
    pnode = (pal_lineage_node_t *)pal_lineage_find_node(&g_h.lineage, 3);
    CHECK(st == PAL_OK && pnode != NULL && pnode->alive == 0U && pnode->death_tick == 7U &&
          pnode->death_cause == (uint8_t)PAL_DEATH_ENERGY_EXHAUSTED, "lineage_record_death_ok");

    /* Structural test 4: inconsistent standalone lineage (missing parent node) leaves ZERO side effects */
    init_harness(100U, false, 4U, 16U, false, 0U);
    ps = spawn_manual_org(50, 64, 5U, 1U, 1U, &g0);
    pal_lineage_init(&g_h.lineage); /* remove parent node while keeping parent org live */
    pal_repro_config_default(&rcfg);
    rcfg.mutation_rate_q32 = UINT64_C(0);
    pal_prng_seed(&rng, 456U);
    {
        int32_t oid_before = g_h.next_oid;
        int32_t e_before = g_h.organisms[ps].energy;
        uint32_t pmem_before = g_h.peak_mem;
        st = call_repro(&rcfg, ps, &rng, 1U, 6U, 0U, false, NULL, &res);
        CHECK(st == PAL_ERR_OUT_OF_BOUNDS && g_h.next_oid == oid_before &&
              g_h.organisms[ps].energy == e_before &&
              g_h.organisms[ps].reproduction_count == 0U &&
              g_h.organisms[ps].reproduced_this_tick == 0U &&
              g_h.org_arena.used_count == 1U &&
              g_h.genome_arena.used_count == 1U &&
              pal_env_total_occupants(&g_h.env) == 1U &&
              g_h.peak_mem == pmem_before,
              "lineage_missing_parent_no_commit_side_effects");
    }

    /* Structural test 5: successful mutated birth forwards events to buffer AND callback */
    init_harness(101U, false, 4U, 16U, false, 0U);
    ps = spawn_manual_org(50, 64, 5U, 1U, 1U, &g0);
    pal_repro_config_default(&rcfg);
    (void)pal_prob_thresh_from_ppm(500000U, &rcfg.mutation_rate_q32);
    pal_prng_seed(&rng, 20261215U);
    {
        pal_mutation_event_t ev_s[PAL_MAX_MUTATION_EVENTS];
        pal_mutation_event_buf_t eb;
        test_mut_cb_ctx_t mctx = { 0U };
        pal_repro_runtime_t rt;
        pal_repro_hooks_t hooks;

        pal_mutation_event_buf_init(&eb, ev_s, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        rt.org_arena = &g_h.org_arena;
        rt.genome_arena = &g_h.genome_arena;
        rt.organisms = g_h.organisms;
        rt.genomes = g_h.genomes;
        rt.lineage = &g_h.lineage;
        rt.next_organism_id = &g_h.next_oid;
        rt.failure_reason_counts = g_h.fail_counts;
        rt.pending_lineage_births = 0U;
        rt.defer_lineage_record = 0U;
        rt._pad[0] = 0U;
        rt._pad[1] = 0U;
        rt._pad[2] = 0U;

        hooks.memory_check_fn = NULL;
        hooks.on_mem_fail_fn = NULL;
        hooks.on_mem_allocated_fn = h_on_mem_alloc;
        hooks.structural_check_fn = NULL;
        hooks.mutation_events = &eb;
        hooks.mutation_cb = h_mut_cb;
        hooks.user_ctx = &mctx;

        st = pal_repro_attempt(
            &rcfg,
            &g_h.organisms[ps],
            &g_h.genomes[g_h.organisms[ps].genome_slot],
            &g_h.env,
            &rng,
            1U,
            7U,
            0U,
            &rt,
            &hooks,
            &res
        );
        CHECK(st == PAL_OK && res.spawned == 1U && res.mutate_result.events_emitted > 0U &&
              eb.count == res.mutate_result.events_emitted &&
              mctx.cb_count == (uint32_t)res.mutate_result.events_emitted &&
              g_h.organisms[res.child_org_slot].inherited_mutation_count == res.mutate_result.events_emitted,
              "mutated_birth_forwards_events_and_callback");
    }
}

static void run_cross_language_fixtures(void) {
    pal_genome_t g0;
    pal_repro_config_t rcfg;
    pal_repro_result_t res;
    pal_prng_t rng;
    pal_status_t st;
    uint32_t ps;
    uint32_t dummy_slot;
    pal_mutation_event_t ev_storage[PAL_MAX_MUTATION_EVENTS];
    pal_mutation_event_buf_t ebuf;

    (void)pal_genome_init_default_forager(&g0);

    /* R00: success same cell */
    init_harness(101U, false, 3U, 8U, true, 8192U);
    ps = spawn_manual_org(30, 60, 4U, 1U, 1U, &g0);
    pal_repro_config_default(&rcfg);
    rcfg.reproduction_energy_threshold = 28;
    rcfg.reproduction_energy_cost = 14;
    rcfg.offspring_initial_energy = 14;
    rcfg.min_reproduction_age = 2U;
    rcfg.mutation_rate_q32 = UINT64_C(0);
    pal_prng_seed(&rng, 500U);
    st = call_repro(&rcfg, ps, &rng, 1U, 10U, 0U, true, NULL, &res);
    CHECK(st == PAL_OK && res.spawned == 1U, "R00_success_same_cell");
    capture_snap(0U, &g_h.organisms[ps], &res, &rng);

    /* R01: prefer_adjacent=1 with N=(1,0) full -> chooses E=(2,1) */
    init_harness(102U, false, 1U, 8U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 1U, 1U, &g0);
    dummy_slot = spawn_manual_org(20, 60, 0U, 1U, 0U, &g0); /* fills N */
    (void)dummy_slot;
    pal_prng_seed(&rng, 501U);
    st = call_repro(&rcfg, ps, &rng, 2U, 11U, 1U, false, NULL, &res);
    CHECK(st == PAL_OK && res.spawned == 1U && res.child_x == 2U && res.child_y == 1U, "R01_prefer_adj_east");
    capture_snap(1U, &g_h.organisms[ps], &res, &rng);

    /* R02: toroidal wrap at (0,0) with prefer_adjacent=1 -> chooses N wrap (0,3) */
    init_harness(103U, true, 1U, 8U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 0U, 0U, &g0);
    pal_prng_seed(&rng, 502U);
    st = call_repro(&rcfg, ps, &rng, 1U, 12U, 1U, false, NULL, &res);
    CHECK(st == PAL_OK && res.spawned == 1U && res.child_x == 0U && res.child_y == 3U, "R02_toroidal_wrap_north");
    capture_snap(2U, &g_h.organisms[ps], &res, &rng);

    /* R03: dead gate */
    init_harness(104U, false, 3U, 8U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 1U, 1U, &g0);
    g_h.organisms[ps].alive = 0U;
    pal_prng_seed(&rng, 503U);
    st = call_repro(&rcfg, ps, &rng, 1U, 13U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_DEAD, "R03_gate_dead");
    capture_snap(3U, &g_h.organisms[ps], &res, &rng);

    /* R04: already reproduced gate */
    init_harness(105U, false, 3U, 8U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 1U, 1U, &g0);
    g_h.organisms[ps].reproduced_this_tick = 1U;
    pal_prng_seed(&rng, 504U);
    st = call_repro(&rcfg, ps, &rng, 1U, 14U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_ALREADY_REPRODUCED, "R04_gate_already_repro");
    capture_snap(4U, &g_h.organisms[ps], &res, &rng);

    /* R05: low energy gate */
    init_harness(106U, false, 3U, 8U, false, 0U);
    ps = spawn_manual_org(27, 60, 4U, 1U, 1U, &g0);
    pal_prng_seed(&rng, 505U);
    st = call_repro(&rcfg, ps, &rng, 1U, 15U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_LOW_ENERGY, "R05_gate_low_energy");
    capture_snap(5U, &g_h.organisms[ps], &res, &rng);

    /* R06: low age gate */
    init_harness(107U, false, 3U, 8U, false, 0U);
    ps = spawn_manual_org(35, 60, 1U, 1U, 1U, &g0);
    pal_prng_seed(&rng, 506U);
    st = call_repro(&rcfg, ps, &rng, 1U, 16U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_LOW_AGE, "R06_gate_low_age");
    capture_snap(6U, &g_h.organisms[ps], &res, &rng);

    /* R07: max population gate */
    init_harness(108U, false, 3U, 4U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 1U, 1U, &g0);
    pal_prng_seed(&rng, 507U);
    st = call_repro(&rcfg, ps, &rng, 4U, 17U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_MAX_POPULATION, "R07_gate_max_pop");
    capture_snap(7U, &g_h.organisms[ps], &res, &rng);

    /* R08: cell full gate (0 RNG draws) */
    init_harness(109U, false, 1U, 16U, false, 0U);
    ps = spawn_manual_org(35, 60, 4U, 0U, 0U, &g0);
    (void)spawn_manual_org(20, 60, 0U, 1U, 0U, &g0); /* E */
    (void)spawn_manual_org(20, 60, 0U, 0U, 1U, &g0); /* S */
    (void)pal_prob_thresh_from_ppm(500000U, &rcfg.mutation_rate_q32);
    pal_prng_seed(&rng, 508U);
    st = call_repro(&rcfg, ps, &rng, 3U, 18U, 0U, false, NULL, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_CELL_FULL, "R08_gate_cell_full");
    capture_snap(8U, &g_h.organisms[ps], &res, &rng);

    /* R09: memory budget fail AFTER mutate_genome (50% rate -> consumes RNG!) */
    /* Baseline 1 founder (len=8): 512 + 64 + 32 + 24 = 632 B. Child >= 720 B -> budget=700 B rejects child */
    init_harness(110U, false, 3U, 8U, true, 700U);
    ps = spawn_manual_org(35, 60, 4U, 1U, 1U, &g0);
    (void)pal_prob_thresh_from_ppm(500000U, &rcfg.mutation_rate_q32);
    pal_mutation_event_buf_init(&ebuf, ev_storage, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    pal_prng_seed(&rng, 20261215U);
    st = call_repro(&rcfg, ps, &rng, 1U, 19U, 0U, true, &ebuf, &res);
    CHECK(st == PAL_OK && res.failed == 1U && res.fail_reason == (uint8_t)PAL_REPRO_FAIL_MEMORY_BUDGET &&
          g_h.acct.allocation_failures == 1U && g_h.next_oid == 2 && ebuf.count == 0U,
          "R09_mem_fail_preserves_mut_rng_no_events");
    capture_snap(9U, &g_h.organisms[ps], &res, &rng);
}

int main(void) {
    g_pal_repro_report.magic = PAL_REPRO_REPORT_MAGIC;
    g_pal_repro_report.tests_run = 0U;
    g_pal_repro_report.tests_passed = 0U;
    g_pal_repro_report.tests_failed = 0U;
    g_pal_repro_report.first_fail_line = 0U;

    emu_uart_puts("PALIMPSEST M2.1.3-A C99 Reproduction Tests\n");
    run_unit_and_structural_tests();
    run_cross_language_fixtures();

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_repro_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_repro_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_repro_report.tests_failed == 0U) ? 0 : 1;
}
