#include "palimpsest/pal_repro.h"

void pal_repro_config_default(pal_repro_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg->reproduction_energy_threshold = 30;
    cfg->reproduction_energy_cost = 16;
    cfg->offspring_initial_energy = 14;
    cfg->min_reproduction_age = 2U;
    (void)pal_prob_thresh_from_ppm(50000U, &cfg->mutation_rate_q32); /* 0.05 */
    cfg->min_genome_length = (uint16_t)PAL_MIN_GENOME_LEN;
    cfg->max_genome_length = (uint16_t)PAL_MAX_GENOME_LEN;
    cfg->_pad[0] = 0U;
    cfg->_pad[1] = 0U;
    cfg->_pad[2] = 0U;
    cfg->_pad[3] = 0U;
}

pal_status_t pal_repro_config_validate(const pal_repro_config_t *cfg) {
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (cfg->reproduction_energy_threshold < 1 ||
        cfg->reproduction_energy_threshold > PAL_MAX_ENERGY_VAL) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->reproduction_energy_cost < 1 ||
        cfg->reproduction_energy_cost > cfg->reproduction_energy_threshold) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->offspring_initial_energy < 1 ||
        cfg->offspring_initial_energy > PAL_MAX_ENERGY_VAL) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->mutation_rate_q32 > PAL_Q32_ONE) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->min_genome_length < (uint16_t)PAL_MIN_GENOME_LEN ||
        cfg->max_genome_length < cfg->min_genome_length ||
        cfg->max_genome_length > (uint16_t)PAL_MAX_GENOME_LEN) {
        return PAL_ERR_GENOME_LENGTH;
    }
    return PAL_OK;
}

void pal_repro_result_zero(pal_repro_result_t *res) {
    if (res == NULL) {
        return;
    }
    res->spawned = 0U;
    res->failed = 0U;
    res->fail_reason = 0U;
    res->_pad = 0U;
    res->child_id = PAL_INVALID_ORGANISM_ID;
    res->child_x = 0U;
    res->child_y = 0U;
    res->child_org_slot = PAL_INVALID_SLOT;
    res->child_genome_slot = PAL_INVALID_SLOT;
    res->mutate_result.events_emitted = 0U;
    res->mutate_result.events_changed_instruction = 0U;
    res->mutate_result.substitution_count = 0U;
    res->mutate_result.insertion_count = 0U;
    res->mutate_result.deletion_count = 0U;
    res->mutate_result.substitution_retries = 0U;
    res->mutate_result.genome_changed = 0U;
    res->mutate_result.insert_blocked_max_len = 0U;
    res->mutate_result.delete_blocked_min_len = 0U;
    res->mutate_result._pad = 0U;
}

static void record_repro_fail(
    pal_organism_t *parent,
    pal_repro_runtime_t *rt,
    pal_repro_fail_reason_t reason,
    pal_repro_result_t *out_result
) {
    parent->reproduction_failures += 1U;
    if (rt->failure_reason_counts != NULL && (uint32_t)reason < PAL_NUM_REPRO_FAIL_REASONS) {
        rt->failure_reason_counts[(uint32_t)reason] += 1U;
    }
    out_result->spawned = 0U;
    out_result->failed = 1U;
    out_result->fail_reason = (uint8_t)reason;
}

static void forward_mutation_events(
    const pal_mutation_event_buf_t *staged,
    const pal_repro_hooks_t *hooks
) {
    uint16_t i;
    if (staged == NULL || hooks == NULL) {
        return;
    }
    for (i = 0U; i < staged->count; ++i) {
        const pal_mutation_event_t *ev = &staged->events[i];
        if (hooks->mutation_events != NULL) {
            pal_mutation_event_buf_t *dst = hooks->mutation_events;
            if (dst->count < dst->capacity) {
                dst->events[dst->count] = *ev;
                dst->count += 1U;
            } else {
                dst->overflowed = 1U;
                dst->dropped_count += 1U;
            }
        }
        if (hooks->mutation_cb != NULL) {
            hooks->mutation_cb(ev, hooks->user_ctx);
        }
    }
}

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
) {
    pal_status_t st;
    uint32_t next_attempts = 0U;
    uint32_t next_failures = 0U;
    uint16_t cx = 0U;
    uint16_t cy = 0U;
    pal_genome_t work_child_genome;
    pal_organism_t work_child_org;
    pal_mutate_config_t mcfg;
    pal_mutation_event_t staged_storage[PAL_MAX_MUTATION_EVENTS];
    pal_mutation_event_buf_t staged_buf;
    pal_mutation_event_buf_t *staged_ptr = NULL;
    bool need_events;
    uint32_t org_slot = PAL_INVALID_INDEX;
    uint32_t gen_slot = PAL_INVALID_INDEX;
    void *org_ptr = NULL;
    void *gen_ptr = NULL;
    int32_t child_id;
    int32_t child_energy;

    if (cfg == NULL || parent == NULL || parent_genome == NULL || env == NULL ||
        rng == NULL || rt == NULL || rt->org_arena == NULL || rt->genome_arena == NULL ||
        rt->organisms == NULL || rt->genomes == NULL || rt->next_organism_id == NULL ||
        out_result == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    pal_repro_result_zero(out_result);

    st = pal_repro_config_validate(cfg);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_env_config_validate(&env->config);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_organism_validate(parent);
    if (st != PAL_OK) {
        return st;
    }
    if (!pal_env_in_bounds(env, (int32_t)parent->grid_x, (int32_t)parent->grid_y)) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    st = pal_genome_validate(parent_genome, cfg->min_genome_length, cfg->max_genome_length);
    if (st != PAL_OK) {
        return st;
    }
    if (hooks != NULL && hooks->mutation_events != NULL) {
        const pal_mutation_event_buf_t *mb = hooks->mutation_events;
        if (mb->capacity > 0U && mb->events == NULL) {
            return PAL_ERR_NULL_ARG;
        }
        if (mb->count > mb->capacity) {
            return PAL_ERR_INVALID_ARG;
        }
    }
    if (!pal_u32_add_checked(parent->reproduction_attempts, 1U, &next_attempts) ||
        !pal_u32_add_checked(parent->reproduction_failures, 1U, &next_failures)) {
        return PAL_ERR_OVERFLOW;
    }

    /* Prepare Phase step 2: unconditional attempt increment */
    parent->reproduction_attempts = next_attempts;

    /* Prepare Phase step 3: strict Python eligibility gates 1..5 (0 RNG draws) */
    if (parent->alive == 0U) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_DEAD, out_result);
        return PAL_OK;
    }
    if (parent->reproduced_this_tick != 0U) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_ALREADY_REPRODUCED, out_result);
        return PAL_OK;
    }
    if (parent->energy < cfg->reproduction_energy_threshold) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_LOW_ENERGY, out_result);
        return PAL_OK;
    }
    if (parent->age < cfg->min_reproduction_age) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_LOW_AGE, out_result);
        return PAL_OK;
    }
    if (current_population >= (uint32_t)env->config.max_population) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_MAX_POPULATION, out_result);
        return PAL_OK;
    }

    /* Prepare Phase step 4: Gate 6 target-cell lookup (0 RNG draws) */
    if (!pal_env_find_reproduction_cell(
            env,
            parent->grid_x,
            parent->grid_y,
            (prefer_adjacent != 0U),
            &cx,
            &cy
        )) {
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_CELL_FULL, out_result);
        return PAL_OK;
    }

    /* Prepare Phase step 5: inherited genome mutation (CONSUMES RNG when rate > 0) */
    pal_mutate_config_default(&mcfg);
    mcfg.mutation_rate_q32 = cfg->mutation_rate_q32;
    mcfg.tick = tick;
    mcfg.min_length = cfg->min_genome_length;
    mcfg.max_length = cfg->max_genome_length;
    mcfg.source = (uint8_t)PAL_MUT_SOURCE_INHERITED;
    mcfg.allow_indel = 1U;

    need_events = (hooks != NULL && (hooks->mutation_events != NULL || hooks->mutation_cb != NULL));
    if (need_events) {
        pal_mutation_event_buf_init(&staged_buf, staged_storage, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        staged_ptr = &staged_buf;
    }

    st = pal_mutate_genome(
        parent_genome,
        &mcfg,
        rng,
        &work_child_genome,
        &out_result->mutate_result,
        staged_ptr,
        NULL,
        NULL
    );
    if (st != PAL_OK) {
        return st;
    }

    /* Prepare Phase step 6: modeled memory admission (0 RNG draws; RNG draws preserved on fail!) */
    if (hooks != NULL && hooks->memory_check_fn != NULL &&
        !hooks->memory_check_fn(work_child_genome.length, hooks->user_ctx)) {
        if (hooks->on_mem_fail_fn != NULL) {
            hooks->on_mem_fail_fn(hooks->user_ctx);
        }
        record_repro_fail(parent, rt, PAL_REPRO_FAIL_MEMORY_BUDGET, out_result);
        return PAL_OK;
    }

    /* Prepare Phase step 7: structural capacity & arithmetic pre-checks (0 Commit changes on fail!) */
    if (*rt->next_organism_id < 1 || *rt->next_organism_id >= INT32_MAX ||
        parent->generation == UINT32_MAX ||
        parent->reproduction_count == UINT32_MAX) {
        return PAL_ERR_OVERFLOW;
    }
    if (parent->energy < cfg->reproduction_energy_cost) {
        return PAL_ERR_INVALID_ARG;
    }
    if (rt->org_arena->used_count >= rt->org_arena->capacity ||
        rt->genome_arena->used_count >= rt->genome_arena->capacity ||
        !pal_env_can_place(env, (int32_t)cx, (int32_t)cy)) {
        return PAL_ERR_CAPACITY;
    }
    if (rt->lineage != NULL) {
        uint32_t projected_nodes = 0U;
        if (!pal_u32_add_checked(rt->lineage->count, rt->pending_lineage_births, &projected_nodes) ||
            projected_nodes >= PAL_MAX_LINEAGE_NODES) {
            return PAL_ERR_CAPACITY;
        }
        if (rt->defer_lineage_record == 0U) {
            const pal_lineage_node_t *pnode;
            if (pal_lineage_find_node(rt->lineage, *rt->next_organism_id) != NULL) {
                return PAL_ERR_INVALID_ARG;
            }
            if (parent->organism_id != PAL_NO_PARENT_ID) {
                pnode = pal_lineage_find_node(rt->lineage, parent->organism_id);
                if (pnode == NULL) {
                    return PAL_ERR_OUT_OF_BOUNDS;
                }
                if (pnode->first_child_id != PAL_INVALID_ORGANISM_ID &&
                    pal_lineage_find_node(rt->lineage, pnode->last_child_id) == NULL) {
                    return PAL_ERR_OUT_OF_BOUNDS;
                }
            }
        }
    }
    if (hooks != NULL && hooks->structural_check_fn != NULL &&
        !hooks->structural_check_fn(hooks->user_ctx)) {
        return PAL_ERR_CAPACITY;
    }

    /* Commit Phase step 1: reversible allocations & child/environment construction */
    st = pal_slot_arena_alloc(rt->org_arena, &org_slot, &org_ptr);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_slot_arena_alloc(rt->genome_arena, &gen_slot, &gen_ptr);
    if (st != PAL_OK) {
        (void)pal_slot_arena_free(rt->org_arena, org_slot);
        return st;
    }

    st = pal_genome_copy(&rt->genomes[gen_slot], &work_child_genome);
    if (st != PAL_OK) {
        (void)pal_slot_arena_free(rt->genome_arena, gen_slot);
        (void)pal_slot_arena_free(rt->org_arena, org_slot);
        return st;
    }

    child_id = *rt->next_organism_id;
    child_energy = (cfg->offspring_initial_energy < parent->max_energy)
                       ? cfg->offspring_initial_energy
                       : parent->max_energy;

    st = pal_organism_init_child(
        &work_child_org,
        child_id,
        parent->organism_id,
        (uint16_t)gen_slot,
        child_energy,
        parent->max_energy,
        parent->max_lifespan,
        cx,
        cy,
        parent->generation + 1U,
        tick,
        out_result->mutate_result.events_emitted
    );
    if (st != PAL_OK) {
        (void)pal_slot_arena_free(rt->genome_arena, gen_slot);
        (void)pal_slot_arena_free(rt->org_arena, org_slot);
        return st;
    }

    st = pal_env_add_occupant(env, child_id, (uint16_t)org_slot, cx, cy);
    if (st != PAL_OK) {
        (void)pal_slot_arena_free(rt->genome_arena, gen_slot);
        (void)pal_slot_arena_free(rt->org_arena, org_slot);
        return st;
    }

    /* Commit Phase step 2: notify memory allocation before child & lineage become live, then commit */
    if (hooks != NULL && hooks->on_mem_allocated_fn != NULL) {
        hooks->on_mem_allocated_fn(work_child_genome.length, hooks->user_ctx);
    }

    rt->organisms[org_slot] = work_child_org;

    if (rt->lineage != NULL && rt->defer_lineage_record == 0U) {
        st = pal_lineage_record_organism(rt->lineage, &rt->organisms[org_slot], work_child_genome.length);
        if (st != PAL_OK) {
            (void)pal_env_remove_occupant(env, child_id, cx, cy);
            rt->organisms[org_slot].alive = 0U;
            rt->organisms[org_slot].organism_id = PAL_INVALID_ORGANISM_ID;
            rt->organisms[org_slot].genome_slot = PAL_INVALID_SLOT;
            (void)pal_slot_arena_free(rt->genome_arena, gen_slot);
            (void)pal_slot_arena_free(rt->org_arena, org_slot);
            return st;
        }
    }

    *rt->next_organism_id = child_id + 1;
    parent->energy -= cfg->reproduction_energy_cost;
    parent->reproduction_count += 1U;
    parent->reproduced_this_tick = 1U;

    if (need_events) {
        forward_mutation_events(&staged_buf, hooks);
    }

    out_result->spawned = 1U;
    out_result->failed = 0U;
    out_result->fail_reason = 0U;
    out_result->child_id = child_id;
    out_result->child_x = cx;
    out_result->child_y = cy;
    out_result->child_org_slot = (uint16_t)org_slot;
    out_result->child_genome_slot = (uint16_t)gen_slot;
    return PAL_OK;
}
