#include "palimpsest/pal_simulation.h"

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
    return PAL_OK;
}

static void sim_clear_state(pal_sim_t *sim, uint32_t recorded_failures) {
    size_t i;
    sim->living_count = 0U;
    sim->next_organism_id = PAL_INVALID_ORGANISM_ID;
    sim->peak_population = 0U;
    sim->current_tick = 0U;
    sim->peak_memory_used_bytes = 0U;
    sim->final_memory_used_bytes = 0U;
    sim->init_alloc_failures = recorded_failures;
    sim->initialized = 0U;
    pal_lineage_init(&sim->lineage);

    for (i = 0U; i < (size_t)PAL_MAX_POPULATION; ++i) {
        sim->living_slots[i] = PAL_INVALID_SLOT;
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
