#include "palimpsest/pal_simulation.h"

typedef struct {
    pal_sim_t   *sim;
    uint32_t     new_children_count;
    uint32_t     tick_peak_mem;
    uint16_t     pending_child_slot;
    uint16_t     _pad;
    uint32_t     tick_repro_failures[PAL_NUM_REPRO_FAIL_REASONS];
    pal_status_t fatal_status;
} sim_turn_ctx_t;

void pal_sim_config_default(pal_sim_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg->seed = UINT64_C(42);
    cfg->ticks = 100U;
    cfg->initial_population = 12U;
    cfg->max_instructions_per_tick = 16U;
    cfg->initial_energy = 24;
    cfg->max_energy = 60;
    cfg->max_lifespan = 80U;
    cfg->basal_metabolic_cost = 1;
    cfg->min_genome_length = PAL_MIN_GENOME_LEN;
    cfg->max_genome_length = PAL_MAX_GENOME_LEN;
    cfg->stop_on_extinction = 1U;
    cfg->_pad[0] = 0U;
    cfg->_pad[1] = 0U;
    cfg->_pad[2] = 0U;
    pal_env_config_default(&cfg->env);
    (void)pal_mem_budget_config_default(&cfg->memory_budget, false, 0U);
    pal_repro_config_default(&cfg->reproduction);
    pal_exec_cost_profile_reference(&cfg->execution_profile);
}

pal_status_t pal_sim_config_validate(const pal_sim_config_t *cfg) {
    pal_status_t st;
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_env_config_validate(&cfg->env);
    if (st != PAL_OK) {
        return st;
    }
    if (cfg->memory_budget.has_budget_limit != 0U &&
        cfg->memory_budget.total_budget_bytes > cfg->memory_budget.device_sram_ref_bytes) {
        return PAL_ERR_MEMORY_BUDGET;
    }
    if (cfg->initial_population > cfg->env.max_population ||
        cfg->initial_population > PAL_MAX_POPULATION) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->initial_energy < 1 ||
        cfg->max_energy < cfg->initial_energy ||
        cfg->max_energy > PAL_MAX_ENERGY_VAL) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->max_lifespan < 1U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->max_instructions_per_tick < 1U ||
        cfg->max_instructions_per_tick > PAL_MAX_INSNS_PER_TICK) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->min_genome_length < PAL_MIN_GENOME_LEN ||
        cfg->max_genome_length < cfg->min_genome_length ||
        cfg->max_genome_length > PAL_MAX_GENOME_LEN) {
        return PAL_ERR_GENOME_LENGTH;
    }
    if (cfg->basal_metabolic_cost < 0) {
        return PAL_ERR_INVALID_ARG;
    }
    st = pal_repro_config_validate(&cfg->reproduction);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_exec_cost_profile_validate(&cfg->execution_profile);
    if (st != PAL_OK) {
        return st;
    }
    return PAL_OK;
}

static void sim_clear_state(pal_sim_t *sim, uint32_t recorded_failures) {
    size_t i;
    sim->living_count = 0U;
    sim->next_organism_id = PAL_INVALID_ORGANISM_ID;
    sim->peak_population = 0U;
    sim->current_tick = 0U;
    sim->ticks_executed = 0U;
    sim->extinct_at_tick = 0U;
    sim->lineage_exhausted_tick = 0U;
    sim->peak_memory_used_bytes = 0U;
    sim->final_memory_used_bytes = 0U;
    sim->init_alloc_failures = recorded_failures;

    sim->total_births = 0U;
    sim->total_deaths = 0U;
    sim->total_execution_throttles = 0U;
    sim->total_instructions_attempted = 0U;
    sim->total_instructions_executed = 0U;
    sim->total_instructions_blocked_by_budget = 0U;
    sim->total_instructions_rejected_by_energy = 0U;
    sim->total_reproduction_attempts = 0U;
    sim->cumulative_virtual_cost = UINT64_C(0);
    for (i = 0U; i < (size_t)PAL_NUM_OPCODES; ++i) {
        sim->cumulative_instruction_counts[i] = 0U;
        sim->cumulative_throttled_instruction_counts[i] = 0U;
        sim->cumulative_energy_rejected_instruction_counts[i] = 0U;
    }
    for (i = 0U; i < (size_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        sim->total_reproduction_failures_by_reason[i] = 0U;
    }
    sim->deceased_count_total = 0U;
    sim->deceased_age_sum_total = UINT64_C(0);
    sim->total_mutations_all_orgs = UINT64_C(0);
    sim->lifetime_virtual_cost_all_orgs = UINT64_C(0);
    sim->executing_organism_ticks_total = UINT64_C(0);
    sim->max_generation_reached = 0U;
    sim->max_cohort_generation = 0U;
    for (i = 0U; i < (size_t)PAL_MAX_GEN_COHORTS; ++i) {
        sim->cohorts[i].total_organisms = 0U;
        sim->cohorts[i].currently_living = 0U;
        sim->cohorts[i].deceased_count = 0U;
        sim->cohorts[i].total_reproductions = 0U;
        sim->cohorts[i].total_mutations = 0U;
        sim->cohorts[i]._pad = 0U;
        sim->cohorts[i].deceased_age_sum = UINT64_C(0);
    }

    sim->initialized = 0U;
    sim->has_extinct = 0U;
    sim->lineage_capacity_exhausted = 0U;
    sim->cohort_overflowed = 0U;
    pal_lineage_init(&sim->lineage);

    for (i = 0U; i < (size_t)PAL_MAX_POPULATION; ++i) {
        sim->living_slots[i] = PAL_INVALID_SLOT;
        sim->turn_order_scratch[i] = PAL_INVALID_SLOT;
        sim->new_children_slots[i] = PAL_INVALID_SLOT;
        sim->org_in_use[i] = 0U;
        sim->genome_in_use[i] = 0U;
        sim->organisms[i].organism_id = PAL_INVALID_ORGANISM_ID;
        sim->organisms[i].alive = 0U;
        sim->organisms[i].genome_slot = PAL_INVALID_SLOT;
        sim->genomes[i].length = 0U;
    }
    for (i = 0U; i < (size_t)PAL_MAX_GRID_CELLS; ++i) {
        size_t k;
        sim->env.cells[i].resources = 0;
        sim->env.cells[i].occupant_count = 0U;
        for (k = 0U; k < (size_t)PAL_MAX_CELL_CAPACITY; ++k) {
            sim->env.cells[i].occupant_ids[k] = PAL_INVALID_ORGANISM_ID;
            sim->env.cells[i].occupant_slots[k] = PAL_INVALID_SLOT;
        }
    }
}

uint32_t pal_sim_living_genome_inst_sum(const pal_sim_t *sim) {
    uint32_t sum = 0U;
    uint32_t i;
    if (sim == NULL) {
        return 0U;
    }
    for (i = 0U; i < sim->living_count; ++i) {
        uint16_t slot = sim->living_slots[i];
        if (slot < PAL_MAX_POPULATION && sim->organisms[slot].alive != 0U) {
            uint16_t gslot = sim->organisms[slot].genome_slot;
            if (gslot < PAL_MAX_POPULATION) {
                sum += (uint32_t)sim->genomes[gslot].length;
            }
        }
    }
    return sum;
}

static void sim_alive_and_new_sums(
    const sim_turn_ctx_t *ctx,
    uint32_t *out_alive_cnt,
    uint32_t *out_inst_sum
) {
    const pal_sim_t *sim = ctx->sim;
    uint32_t cnt = 0U;
    uint32_t gsum = 0U;
    uint32_t i;

    for (i = 0U; i < sim->living_count; ++i) {
        uint16_t slot = sim->living_slots[i];
        if (slot < PAL_MAX_POPULATION && sim->organisms[slot].alive != 0U) {
            uint16_t gslot = sim->organisms[slot].genome_slot;
            if (gslot < PAL_MAX_POPULATION) {
                cnt += 1U;
                gsum += (uint32_t)sim->genomes[gslot].length;
            }
        }
    }
    for (i = 0U; i < ctx->new_children_count; ++i) {
        uint16_t slot = sim->new_children_slots[i];
        if (slot < PAL_MAX_POPULATION && sim->organisms[slot].alive != 0U) {
            uint16_t gslot = sim->organisms[slot].genome_slot;
            if (gslot < PAL_MAX_POPULATION) {
                cnt += 1U;
                gsum += (uint32_t)sim->genomes[gslot].length;
            }
        }
    }
    *out_alive_cnt = cnt;
    *out_inst_sum = gsum;
}

static void sim_record_peak_bytes(pal_sim_t *sim, sim_turn_ctx_t *ctx, uint32_t used_bytes) {
    if (ctx != NULL && used_bytes > ctx->tick_peak_mem) {
        ctx->tick_peak_mem = used_bytes;
    }
    if (used_bytes > sim->peak_memory_used_bytes) {
        sim->peak_memory_used_bytes = used_bytes;
    }
}

static pal_status_t sim_update_memory_snapshot(pal_sim_t *sim, pal_mem_snapshot_t *out_snap) {
    uint32_t gsum = pal_sim_living_genome_inst_sum(sim);
    pal_mem_snapshot_t snap;
    pal_status_t st = pal_mem_accountant_snapshot(
        &sim->memory_accountant,
        sim->living_count,
        gsum,
        sim->lineage.count,
        &snap
    );
    if (st != PAL_OK) {
        return st;
    }
    if (snap.total_used_bytes > sim->peak_memory_used_bytes) {
        sim->peak_memory_used_bytes = snap.total_used_bytes;
    }
    if (out_snap != NULL) {
        *out_snap = snap;
    }
    return PAL_OK;
}

static bool sim_hook_mem_check(uint16_t child_len, void *user_ctx) {
    sim_turn_ctx_t *ctx = (sim_turn_ctx_t *)user_ctx;
    uint32_t alive_cnt = 0U;
    uint32_t gsum = 0U;
    bool allowed = false;
    pal_status_t st;

    sim_alive_and_new_sums(ctx, &alive_cnt, &gsum);
    st = pal_mem_accountant_can_allocate_child(
        &ctx->sim->memory_accountant,
        alive_cnt,
        gsum,
        ctx->sim->lineage.count,
        (uint32_t)child_len,
        &allowed
    );
    if (st != PAL_OK) {
        ctx->fatal_status = st;
        return false;
    }
    return allowed;
}

static bool sim_hook_growth_check(uint16_t old_len, uint16_t new_len, void *user_ctx) {
    sim_turn_ctx_t *ctx = (sim_turn_ctx_t *)user_ctx;
    uint32_t alive_cnt = 0U;
    uint32_t gsum = 0U;
    bool allowed = false;
    pal_status_t st;

    if (new_len <= old_len) {
        return true;
    }
    sim_alive_and_new_sums(ctx, &alive_cnt, &gsum);
    st = pal_mem_accountant_can_grow_genome(
        &ctx->sim->memory_accountant,
        alive_cnt,
        gsum,
        ctx->sim->lineage.count,
        (uint32_t)(new_len - old_len),
        &allowed
    );
    if (st != PAL_OK) {
        ctx->fatal_status = st;
        return false;
    }
    return allowed;
}

static void sim_hook_on_mem_fail(void *user_ctx) {
    sim_turn_ctx_t *ctx = (sim_turn_ctx_t *)user_ctx;
    pal_mem_accountant_record_failure(&ctx->sim->memory_accountant);
}

static void sim_hook_on_mem_allocated(uint16_t child_len, void *user_ctx) {
    sim_turn_ctx_t *ctx = (sim_turn_ctx_t *)user_ctx;
    pal_sim_t *sim = ctx->sim;
    uint32_t alive_cnt = 0U;
    uint32_t gsum = 0U;
    pal_mem_snapshot_t snap;
    pal_status_t st;

    sim_alive_and_new_sums(ctx, &alive_cnt, &gsum);
    st = pal_mem_accountant_snapshot(
        &sim->memory_accountant,
        alive_cnt + 1U,
        gsum + (uint32_t)child_len,
        sim->lineage.count + 1U,
        &snap
    );
    if (st == PAL_OK) {
        sim_record_peak_bytes(sim, ctx, snap.total_used_bytes);
    }
}

static pal_status_t sim_hook_repro(
    pal_organism_t *parent,
    pal_environment_t *env,
    pal_prng_t *rng,
    uint32_t tick,
    uint8_t prefer_adjacent,
    void *user_ctx
) {
    sim_turn_ctx_t *ctx = (sim_turn_ctx_t *)user_ctx;
    pal_sim_t *sim = ctx->sim;
    pal_repro_runtime_t rt;
    pal_repro_hooks_t rhooks;
    pal_repro_result_t rres;
    pal_status_t st;
    bool use_mem_limit = (sim->memory_accountant.config.has_budget_limit != 0U);

    rt.org_arena = &sim->org_arena;
    rt.genome_arena = &sim->genome_arena;
    rt.organisms = sim->organisms;
    rt.genomes = sim->genomes;
    rt.lineage = &sim->lineage;
    rt.next_organism_id = &sim->next_organism_id;
    rt.failure_reason_counts = ctx->tick_repro_failures;
    rt.pending_lineage_births = 0U;
    rt.defer_lineage_record = 1U;
    rt._pad[0] = 0U;
    rt._pad[1] = 0U;
    rt._pad[2] = 0U;

    rhooks.memory_check_fn = use_mem_limit ? sim_hook_mem_check : NULL;
    rhooks.on_mem_fail_fn = use_mem_limit ? sim_hook_on_mem_fail : NULL;
    rhooks.on_mem_allocated_fn = sim_hook_on_mem_allocated;
    rhooks.structural_check_fn = NULL;
    rhooks.mutation_events = NULL;
    rhooks.mutation_cb = NULL;
    rhooks.user_ctx = ctx;

    st = pal_repro_attempt(
        &sim->config.reproduction,
        parent,
        &sim->genomes[parent->genome_slot],
        env,
        rng,
        sim->living_count + ctx->new_children_count,
        tick,
        prefer_adjacent,
        &rt,
        &rhooks,
        &rres
    );
    if (st != PAL_OK) {
        ctx->fatal_status = st;
        return st;
    }
    if (rres.spawned != 0U) {
        ctx->pending_child_slot = rres.child_org_slot;
    }
    return PAL_OK;
}

static void sim_record_cohort_birth(pal_sim_t *sim, const pal_organism_t *org) {
    if (org->generation > sim->max_generation_reached) {
        sim->max_generation_reached = org->generation;
    }
    if (org->generation < PAL_MAX_GEN_COHORTS) {
        pal_gen_cohort_t *c = &sim->cohorts[org->generation];
        c->total_organisms += 1U;
        c->total_mutations += (uint32_t)org->inherited_mutation_count;
        if (org->generation > sim->max_cohort_generation) {
            sim->max_cohort_generation = org->generation;
        }
    } else {
        sim->cohort_overflowed = 1U;
    }
    sim->total_mutations_all_orgs += (uint64_t)org->inherited_mutation_count;
}

static void sim_record_cohort_death(pal_sim_t *sim, const pal_organism_t *org) {
    sim->deceased_count_total += 1U;
    sim->deceased_age_sum_total += (uint64_t)org->age;
    if (org->generation < PAL_MAX_GEN_COHORTS) {
        pal_gen_cohort_t *c = &sim->cohorts[org->generation];
        c->deceased_count += 1U;
        c->deceased_age_sum += (uint64_t)org->age;
    } else {
        sim->cohort_overflowed = 1U;
    }
}

pal_status_t pal_sim_init(
    pal_sim_t *sim,
    const pal_sim_config_t *cfg,
    const pal_genome_t *founder_templates,
    size_t template_count
) {
    pal_genome_t default_tmpl;
    const pal_genome_t *templates_ptr;
    size_t n_templates;
    size_t i;
    uint16_t idx;
    pal_status_t st;
    pal_mem_snapshot_t init_snap;

    if (sim == NULL || cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    sim_clear_state(sim, 0U);
    st = pal_sim_config_validate(cfg);
    if (st != PAL_OK) {
        return st;
    }

    if (founder_templates != NULL && template_count > 0U) {
        templates_ptr = founder_templates;
        n_templates = template_count;
    } else {
        st = pal_genome_init_default_forager(&default_tmpl);
        if (st != PAL_OK) {
            return st;
        }
        templates_ptr = &default_tmpl;
        n_templates = 1U;
    }

    for (i = 0U; i < n_templates; ++i) {
        st = pal_genome_validate(&templates_ptr[i], cfg->min_genome_length, cfg->max_genome_length);
        if (st != PAL_OK) {
            return st;
        }
    }

    sim->config = *cfg;
    pal_prng_seed(&sim->rng, cfg->seed);

    st = pal_env_init(&sim->env, &cfg->env, &sim->rng);
    if (st != PAL_OK) {
        sim_clear_state(sim, 0U);
        return st;
    }

    st = pal_mem_accountant_init(&sim->memory_accountant, &cfg->memory_budget);
    if (st != PAL_OK) {
        sim_clear_state(sim, 0U);
        return st;
    }

    st = pal_slot_arena_init(
        &sim->org_arena,
        (void *)sim->organisms,
        sim->org_in_use,
        PAL_MAX_POPULATION,
        (uint32_t)sizeof(pal_organism_t)
    );
    if (st != PAL_OK) {
        sim_clear_state(sim, 0U);
        return st;
    }

    st = pal_slot_arena_init(
        &sim->genome_arena,
        (void *)sim->genomes,
        sim->genome_in_use,
        PAL_MAX_POPULATION,
        (uint32_t)sizeof(pal_genome_t)
    );
    if (st != PAL_OK) {
        sim_clear_state(sim, 0U);
        return st;
    }

    pal_lineage_init(&sim->lineage);
    sim->next_organism_id = 1;

    /* Exact mirror of Python Simulation._spawn_founders order & RNG consumption */
    for (idx = 0U; idx < cfg->initial_population; ++idx) {
        size_t open_count = 0U;
        uint32_t pick;
        pal_coord_t pos;
        const pal_genome_t *tmpl;
        uint32_t org_slot = PAL_INVALID_INDEX;
        uint32_t gen_slot = PAL_INVALID_INDEX;
        void *org_ptr = NULL;
        void *gen_ptr = NULL;
        pal_organism_t *org;
        pal_genome_t *gen;
        int32_t oid;

        st = pal_env_collect_open_cells(
            &sim->env,
            sim->open_coords_scratch,
            PAL_MAX_GRID_CELLS,
            &open_count
        );
        if (st != PAL_OK || open_count == 0U) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return (st != PAL_OK) ? st : PAL_ERR_CAPACITY;
        }

        pick = pal_prng_below(&sim->rng, (uint32_t)open_count);
        pos = sim->open_coords_scratch[pick];
        tmpl = &templates_ptr[(size_t)idx % n_templates];

        if (sim->memory_accountant.config.has_budget_limit != 0U) {
            bool allowed = false;
            uint32_t gsum = pal_sim_living_genome_inst_sum(sim);
            st = pal_mem_accountant_can_allocate_child(
                &sim->memory_accountant,
                sim->living_count,
                gsum,
                sim->lineage.count,
                (uint32_t)tmpl->length,
                &allowed
            );
            if (st != PAL_OK || !allowed) {
                pal_mem_accountant_record_failure(&sim->memory_accountant);
                sim_clear_state(sim, sim->memory_accountant.allocation_failures);
                return (st != PAL_OK) ? st : PAL_ERR_MEMORY_BUDGET;
            }
        }

        st = pal_slot_arena_alloc(&sim->org_arena, &org_slot, &org_ptr);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }
        st = pal_slot_arena_alloc(&sim->genome_arena, &gen_slot, &gen_ptr);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }

        org = (pal_organism_t *)org_ptr;
        gen = (pal_genome_t *)gen_ptr;
        st = pal_genome_copy(gen, tmpl);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }

        oid = sim->next_organism_id;
        sim->next_organism_id += 1;

        st = pal_organism_init_founder(
            org,
            oid,
            (uint16_t)gen_slot,
            cfg->initial_energy,
            cfg->max_energy,
            cfg->max_lifespan,
            pos.x,
            pos.y
        );
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }

        st = pal_env_add_occupant(&sim->env, oid, (uint16_t)org_slot, pos.x, pos.y);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }

        sim->living_slots[sim->living_count] = (uint16_t)org_slot;
        sim->living_count += 1U;

        st = pal_lineage_record_organism(&sim->lineage, org, gen->length);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }
        sim_record_cohort_birth(sim, org);

        st = sim_update_memory_snapshot(sim, NULL);
        if (st != PAL_OK) {
            sim_clear_state(sim, sim->memory_accountant.allocation_failures);
            return st;
        }
    }

    sim->peak_population = sim->living_count;
    st = sim_update_memory_snapshot(sim, &init_snap);
    if (st != PAL_OK) {
        sim_clear_state(sim, sim->memory_accountant.allocation_failures);
        return st;
    }
    sim->final_memory_used_bytes = init_snap.total_used_bytes;
    sim->initialized = 1U;
    return PAL_OK;
}

pal_status_t pal_sim_step(pal_sim_t *sim, pal_tick_metrics_t *out_metrics) {
    pal_tick_metrics_t tm;
    sim_turn_ctx_t ctx;
    pal_interp_config_t icfg;
    pal_interp_hooks_t ihooks;
    pal_mem_snapshot_t mem_snap;
    uint32_t tick;
    uint64_t consumed_before;
    int32_t replenished_this_tick = 0;
    uint32_t turn_count;
    uint32_t i;
    uint32_t w;
    uint32_t tick_repro_attempts = 0U;
    pal_status_t st;
    bool use_mem_limit;

    if (sim == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (sim->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (sim->lineage_capacity_exhausted != 0U) {
        return PAL_ERR_CAPACITY;
    }

    pal_tick_metrics_zero(&tm);
    tick = sim->current_tick;
    tm.tick = tick;
    consumed_before = sim->env.total_resources_consumed;

    st = pal_env_replenish(&sim->env, &replenished_this_tick);
    if (st != PAL_OK) {
        return st;
    }

    turn_count = sim->living_count;
    for (i = 0U; i < turn_count; ++i) {
        sim->turn_order_scratch[i] = sim->living_slots[i];
    }
    st = pal_prng_shuffle_u16(&sim->rng, sim->turn_order_scratch, (size_t)turn_count);
    if (st != PAL_OK) {
        return st;
    }

    st = sim_update_memory_snapshot(sim, &mem_snap);
    if (st != PAL_OK) {
        return st;
    }

    ctx.sim = sim;
    ctx.new_children_count = 0U;
    ctx.tick_peak_mem = mem_snap.total_used_bytes;
    ctx.pending_child_slot = PAL_INVALID_SLOT;
    ctx._pad = 0U;
    ctx.fatal_status = PAL_OK;
    for (i = 0U; i < (uint32_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        ctx.tick_repro_failures[i] = 0U;
    }

    icfg.max_instructions_per_tick = sim->config.max_instructions_per_tick;
    icfg.min_genome_length = sim->config.min_genome_length;
    icfg.max_genome_length = sim->config.max_genome_length;
    icfg._pad0 = 0U;
    icfg.basal_metabolic_cost = sim->config.basal_metabolic_cost;
    icfg.reproduction_energy_threshold = sim->config.reproduction.reproduction_energy_threshold;

    use_mem_limit = (sim->memory_accountant.config.has_budget_limit != 0U);
    ihooks.repro_fn = sim_hook_repro;
    ihooks.growth_check_fn = use_mem_limit ? sim_hook_growth_check : NULL;
    ihooks.on_mem_fail_fn = use_mem_limit ? sim_hook_on_mem_fail : NULL;
    ihooks.mutation_events = NULL;
    ihooks.mutation_cb = NULL;
    ihooks.user_ctx = &ctx;

    for (i = 0U; i < turn_count; ++i) {
        uint16_t slot = sim->turn_order_scratch[i];
        pal_organism_t *org = &sim->organisms[slot];
        pal_genome_t *gen;
        pal_exec_result_t eres;
        uint32_t prev_mut;
        uint32_t prev_repro;
        uint32_t prev_vcost;
        uint32_t op;

        if (org->alive == 0U) {
            continue;
        }
        gen = &sim->genomes[org->genome_slot];
        prev_mut = org->mutation_count;
        prev_repro = org->reproduction_count;
        prev_vcost = org->virtual_cost_total;
        ctx.pending_child_slot = PAL_INVALID_SLOT;
        ctx.fatal_status = PAL_OK;

        st = pal_interp_execute_tick(
            &icfg,
            &sim->config.execution_profile,
            org,
            gen,
            &sim->env,
            &sim->rng,
            tick,
            &ihooks,
            &eres
        );
        if (st != PAL_OK) {
            if (st == PAL_ERR_CAPACITY || ctx.fatal_status == PAL_ERR_CAPACITY) {
                sim->lineage_capacity_exhausted = 1U;
                sim->lineage_exhausted_tick = tick;
                return PAL_ERR_CAPACITY;
            }
            return st;
        }

        /* Sync organism deltas into cumulative cohort & run stats */
        {
            uint32_t d_mut = org->mutation_count - prev_mut;
            uint32_t d_repro = org->reproduction_count - prev_repro;
            uint32_t d_vcost = org->virtual_cost_total - prev_vcost;
            sim->total_mutations_all_orgs += (uint64_t)d_mut;
            sim->lifetime_virtual_cost_all_orgs += (uint64_t)d_vcost;
            if (org->generation < PAL_MAX_GEN_COHORTS) {
                sim->cohorts[org->generation].total_mutations += d_mut;
                sim->cohorts[org->generation].total_reproductions += d_repro;
            }
        }

        tm.tick_virtual_cost += eres.virtual_cost;
        tm.instructions_attempted_tick += eres.instructions_attempted;
        tm.instructions_executed_tick += eres.instructions_executed;
        tm.instructions_blocked_by_budget_tick += eres.instructions_blocked_by_budget;
        tm.instructions_rejected_by_energy_tick += eres.instructions_rejected_by_energy;
        if (eres.throttled_by_execution_budget != 0U) {
            tm.execution_budget_throttles_tick += 1U;
        }
        for (op = 0U; op < (uint32_t)PAL_NUM_OPCODES; ++op) {
            tm.instruction_counts[op] += eres.instruction_counts[op];
            sim->cumulative_instruction_counts[op] += eres.instruction_counts[op];
            tm.throttled_instruction_counts_tick[op] += eres.throttled_instruction_counts[op];
            sim->cumulative_throttled_instruction_counts[op] += eres.throttled_instruction_counts[op];
            tm.energy_rejected_instruction_counts_tick[op] += eres.energy_rejected_instruction_counts[op];
            sim->cumulative_energy_rejected_instruction_counts[op] += eres.energy_rejected_instruction_counts[op];
        }

        /* Commit newborn spawned in this turn (matching simulation.py:291-298) */
        if (ctx.pending_child_slot != PAL_INVALID_SLOT) {
            pal_organism_t *child = &sim->organisms[ctx.pending_child_slot];
            const pal_genome_t *child_gen = &sim->genomes[child->genome_slot];
            uint32_t alive_cnt = 0U;
            uint32_t gsum = 0U;
            pal_mem_snapshot_t spawn_snap;

            sim->new_children_slots[ctx.new_children_count] = ctx.pending_child_slot;
            ctx.new_children_count += 1U;

            st = pal_lineage_record_organism(&sim->lineage, child, child_gen->length);
            if (st != PAL_OK) {
                return st;
            }
            sim_record_cohort_birth(sim, child);
            tm.births += 1U;

            sim_alive_and_new_sums(&ctx, &alive_cnt, &gsum);
            st = pal_mem_accountant_snapshot(
                &sim->memory_accountant,
                alive_cnt,
                gsum,
                sim->lineage.count,
                &spawn_snap
            );
            if (st != PAL_OK) {
                return st;
            }
            sim_record_peak_bytes(sim, &ctx, spawn_snap.total_used_bytes);
            ctx.pending_child_slot = PAL_INVALID_SLOT;
        }

        /* Immediate per-turn spatial removal and death record (matching simulation.py:300-306) */
        if (org->alive == 0U) {
            (void)pal_env_remove_occupant(&sim->env, org->organism_id, org->grid_x, org->grid_y);
            (void)pal_lineage_record_death(&sim->lineage, org);
            sim_record_cohort_death(sim, org);
            if (org->death_cause == (uint8_t)PAL_DEATH_LIFESPAN_REACHED) {
                tm.deaths_by_lifespan += 1U;
            } else {
                tm.deaths_by_energy += 1U;
            }
        }
    }

    /* Step 5: survivor compaction, dead slot freeing, and newborn deferral activation */
    w = 0U;
    for (i = 0U; i < sim->living_count; ++i) {
        uint16_t slot = sim->living_slots[i];
        if (sim->organisms[slot].alive != 0U) {
            sim->living_slots[w++] = slot;
        } else {
            uint16_t gslot = sim->organisms[slot].genome_slot;
            if (gslot < PAL_MAX_POPULATION && sim->genome_in_use[gslot] != 0U) {
                (void)pal_slot_arena_free(&sim->genome_arena, (uint32_t)gslot);
            }
            sim->organisms[slot].genome_slot = PAL_INVALID_SLOT;
            sim->organisms[slot].organism_id = PAL_INVALID_ORGANISM_ID;
            if (sim->org_in_use[slot] != 0U) {
                (void)pal_slot_arena_free(&sim->org_arena, (uint32_t)slot);
            }
        }
    }
    for (i = 0U; i < ctx.new_children_count; ++i) {
        sim->living_slots[w++] = sim->new_children_slots[i];
    }
    sim->living_count = w;

    tm.deaths = tm.deaths_by_energy + tm.deaths_by_lifespan;
    sim->total_births += tm.births;
    sim->total_deaths += tm.deaths;
    if (sim->living_count > sim->peak_population) {
        sim->peak_population = sim->living_count;
    }
    sim->cumulative_virtual_cost += (uint64_t)tm.tick_virtual_cost;
    sim->total_execution_throttles += tm.execution_budget_throttles_tick;
    sim->total_instructions_attempted += tm.instructions_attempted_tick;
    sim->total_instructions_executed += tm.instructions_executed_tick;
    sim->total_instructions_blocked_by_budget += tm.instructions_blocked_by_budget_tick;
    sim->total_instructions_rejected_by_energy += tm.instructions_rejected_by_energy_tick;
    sim->executing_organism_ticks_total += (uint64_t)turn_count;

    tick_repro_attempts = tm.births;
    for (i = 0U; i < (uint32_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        tm.reproduction_failures_by_reason_tick[i] = ctx.tick_repro_failures[i];
        sim->total_reproduction_failures_by_reason[i] += ctx.tick_repro_failures[i];
        tick_repro_attempts += ctx.tick_repro_failures[i];
    }
    sim->total_reproduction_attempts += tick_repro_attempts;

    st = sim_update_memory_snapshot(sim, &mem_snap);
    if (st != PAL_OK) {
        return st;
    }
    sim->final_memory_used_bytes = mem_snap.total_used_bytes;
    sim_record_peak_bytes(sim, &ctx, mem_snap.total_used_bytes);

    if (sim->living_count == 0U && sim->has_extinct == 0U) {
        sim->has_extinct = 1U;
        sim->extinct_at_tick = tick;
    }

    if (out_metrics != NULL) {
        tm.deceased_count_total = sim->deceased_count_total;
        tm.deceased_age_sum_total = sim->deceased_age_sum_total;
        tm.max_lineage_depth = pal_lineage_max_depth(&sim->lineage);
        tm.cumulative_virtual_cost = sim->cumulative_virtual_cost;
        tm.resources_consumed_tick = (uint32_t)(sim->env.total_resources_consumed - consumed_before);
        tm.resources_replenished_tick = (uint32_t)replenished_this_tick;
        tm.total_env_resources = pal_env_total_resources(&sim->env);
        tm.memory_used_bytes = mem_snap.total_used_bytes;
        tm.peak_memory_used_bytes_tick = ctx.tick_peak_mem;
        tm.memory_budget_bytes = mem_snap.budget_bytes;
        tm.has_memory_budget = mem_snap.has_budget_limit;
        tm.memory_allocation_failures_cumulative = mem_snap.allocation_failures;
        tm.has_execution_budget = sim->config.execution_profile.has_virtual_budget;
        tm.execution_budget_per_tick = sim->config.execution_profile.virtual_budget_per_tick;
        tm.executing_organisms = turn_count;
        tm.reproduction_attempts_tick = tick_repro_attempts;
        tm.reproduction_successes_tick = tm.births;

        st = pal_metrics_compute_living_aggregates(
            sim->organisms,
            sim->genomes,
            sim->living_slots,
            sim->living_count,
            &tm
        );
        if (st != PAL_OK) {
            return st;
        }
        *out_metrics = tm;
    }

    sim->ticks_executed += 1U;
    sim->current_tick += 1U;
    return PAL_OK;
}

pal_status_t pal_sim_get_summary(const pal_sim_t *sim, pal_run_summary_t *out_summary) {
    size_t i;

    if (sim == NULL || out_summary == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    pal_run_summary_zero(out_summary);
    out_summary->seed = sim->config.seed;
    out_summary->ticks_requested = sim->config.ticks;
    out_summary->ticks_executed = sim->ticks_executed;
    out_summary->extinct_at_tick = sim->extinct_at_tick;
    out_summary->has_extinct = sim->has_extinct;
    out_summary->lineage_capacity_exhausted = sim->lineage_capacity_exhausted;
    out_summary->lineage_exhausted_tick = sim->lineage_exhausted_tick;
    out_summary->cohort_overflowed = sim->cohort_overflowed;
    out_summary->has_memory_budget = sim->memory_accountant.config.has_budget_limit;
    out_summary->has_execution_budget = sim->config.execution_profile.has_virtual_budget;
    out_summary->final_population = sim->living_count;
    out_summary->peak_population = sim->peak_population;
    out_summary->total_births = sim->total_births;
    out_summary->total_deaths = sim->total_deaths;
    out_summary->total_mutations = (uint32_t)sim->total_mutations_all_orgs;
    out_summary->max_generation_reached = sim->max_generation_reached;
    out_summary->max_lineage_depth = pal_lineage_max_depth(&sim->lineage);
    out_summary->lineage_nodes_recorded = sim->lineage.count;
    out_summary->cumulative_virtual_execution_cost = sim->cumulative_virtual_cost;
    for (i = 0U; i < (size_t)PAL_NUM_OPCODES; ++i) {
        out_summary->cumulative_instruction_counts[i] = sim->cumulative_instruction_counts[i];
        out_summary->cumulative_throttled_instruction_counts[i] =
            sim->cumulative_throttled_instruction_counts[i];
        out_summary->cumulative_energy_rejected_instruction_counts[i] =
            sim->cumulative_energy_rejected_instruction_counts[i];
    }
    out_summary->total_resources_consumed = sim->env.total_resources_consumed;
    out_summary->total_resources_replenished = sim->env.total_resources_replenished;
    out_summary->memory_budget_bytes = sim->memory_accountant.config.total_budget_bytes;
    out_summary->peak_memory_used_bytes = sim->peak_memory_used_bytes;
    out_summary->final_memory_used_bytes = sim->final_memory_used_bytes;
    out_summary->total_memory_allocation_failures = sim->memory_accountant.allocation_failures;
    out_summary->execution_budget_per_tick = sim->config.execution_profile.virtual_budget_per_tick;
    out_summary->total_execution_budget_throttles = sim->total_execution_throttles;
    out_summary->total_instructions_attempted = sim->total_instructions_attempted;
    out_summary->total_instructions_executed = sim->total_instructions_executed;
    out_summary->total_instructions_blocked_by_budget = sim->total_instructions_blocked_by_budget;
    out_summary->total_instructions_rejected_by_energy = sim->total_instructions_rejected_by_energy;
    out_summary->total_reproduction_attempts = sim->total_reproduction_attempts;
    for (i = 0U; i < (size_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        out_summary->total_reproduction_failures_by_reason[i] =
            sim->total_reproduction_failures_by_reason[i];
    }
    out_summary->deceased_count_total = sim->deceased_count_total;
    out_summary->deceased_age_sum_total = sim->deceased_age_sum_total;
    out_summary->executing_organism_ticks_total = sim->executing_organism_ticks_total;
    out_summary->lifetime_virtual_cost_all_orgs = sim->lifetime_virtual_cost_all_orgs;
    out_summary->total_organisms_created = sim->lineage.count;
    out_summary->max_cohort_generation = sim->max_cohort_generation;
    for (i = 0U; i < (size_t)PAL_MAX_GEN_COHORTS; ++i) {
        out_summary->cohorts[i] = sim->cohorts[i];
        out_summary->cohorts[i].currently_living =
            out_summary->cohorts[i].total_organisms - out_summary->cohorts[i].deceased_count;
    }
    return PAL_OK;
}

pal_status_t pal_sim_run(
    pal_sim_t *sim,
    pal_tick_metrics_t *out_tick_history,
    size_t max_tick_history,
    pal_run_summary_t *out_summary
) {
    uint32_t t;
    pal_status_t st = PAL_OK;

    if (sim == NULL || out_summary == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (max_tick_history > 0U && out_tick_history == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (sim->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }

    for (t = 0U; t < sim->config.ticks; ++t) {
        pal_tick_metrics_t tm;
        pal_tick_metrics_t *tm_dst = NULL;

        if (sim->config.stop_on_extinction != 0U && sim->living_count == 0U) {
            break;
        }
        tm_dst = (out_tick_history != NULL && (size_t)t < max_tick_history) ? &out_tick_history[t] : &tm;
        st = pal_sim_step(sim, tm_dst);
        if (st != PAL_OK) {
            (void)pal_sim_get_summary(sim, out_summary);
            return st;
        }
        if (sim->config.stop_on_extinction != 0U && sim->living_count == 0U) {
            break;
        }
    }

    return pal_sim_get_summary(sim, out_summary);
}
