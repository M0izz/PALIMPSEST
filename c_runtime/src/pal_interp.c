#include "palimpsest/pal_interp.h"

void pal_exec_cost_profile_reference(pal_exec_cost_profile_t *prof) {
    uint8_t op;
    if (prof == NULL) {
        return;
    }
    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        const pal_insn_spec_t *spec = pal_isa_get_spec(op);
        prof->op_virtual_costs[op] = (spec != NULL) ? (uint32_t)spec->virtual_cost : 1U;
    }
    prof->virtual_budget_per_tick = 0U;
    prof->has_virtual_budget = 0U;
    prof->_pad[0] = 0U;
    prof->_pad[1] = 0U;
    prof->_pad[2] = 0U;
}

void pal_exec_cost_profile_asymmetric(pal_exec_cost_profile_t *prof, uint32_t budget_per_tick) {
    static const uint32_t k_asym[PAL_NUM_OPCODES] = {
        1U,  /* NOOP */
        4U,  /* SENSE */
        7U,  /* MOVE */
        3U,  /* GATHER */
        3U,  /* METABOLIZE */
        10U, /* REPRODUCE */
        8U,  /* MUTATE */
        2U,  /* SKIP_IF */
        1U,  /* WAIT */
        1U   /* HALT */
    };
    uint8_t op;
    if (prof == NULL) {
        return;
    }
    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        prof->op_virtual_costs[op] = k_asym[op];
    }
    prof->virtual_budget_per_tick = budget_per_tick;
    prof->has_virtual_budget = (budget_per_tick > 0U) ? 1U : 0U;
    prof->_pad[0] = 0U;
    prof->_pad[1] = 0U;
    prof->_pad[2] = 0U;
}

void pal_exec_cost_profile_uniform_capped(
    pal_exec_cost_profile_t *prof,
    uint32_t uniform_op_cost,
    uint32_t budget_per_tick
) {
    uint8_t op;
    if (prof == NULL) {
        return;
    }
    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        prof->op_virtual_costs[op] = uniform_op_cost;
    }
    prof->virtual_budget_per_tick = budget_per_tick;
    prof->has_virtual_budget = (budget_per_tick > 0U) ? 1U : 0U;
    prof->_pad[0] = 0U;
    prof->_pad[1] = 0U;
    prof->_pad[2] = 0U;
}

pal_status_t pal_exec_cost_profile_validate(const pal_exec_cost_profile_t *prof) {
    uint8_t op;
    if (prof == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        if (prof->op_virtual_costs[op] < 1U) {
            return PAL_ERR_INVALID_ARG;
        }
    }
    if (prof->has_virtual_budget > 1U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (prof->has_virtual_budget != 0U && prof->virtual_budget_per_tick < 1U) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

void pal_interp_config_default(pal_interp_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg->max_instructions_per_tick = 16U;
    cfg->min_genome_length = (uint16_t)PAL_MIN_GENOME_LEN;
    cfg->max_genome_length = (uint16_t)PAL_MAX_GENOME_LEN;
    cfg->_pad0 = 0U;
    cfg->basal_metabolic_cost = 1;
    cfg->reproduction_energy_threshold = 30;
}

pal_status_t pal_interp_config_validate(const pal_interp_config_t *cfg) {
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (cfg->max_instructions_per_tick < 1U ||
        cfg->max_instructions_per_tick > (uint16_t)PAL_MAX_INSNS_PER_TICK) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->min_genome_length < (uint16_t)PAL_MIN_GENOME_LEN ||
        cfg->max_genome_length < cfg->min_genome_length ||
        cfg->max_genome_length > (uint16_t)PAL_MAX_GENOME_LEN) {
        return PAL_ERR_GENOME_LENGTH;
    }
    if (cfg->basal_metabolic_cost < 0 || cfg->reproduction_energy_threshold < 1) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

void pal_exec_result_zero(pal_exec_result_t *res) {
    uint8_t op;
    if (res == NULL) {
        return;
    }
    res->instructions_attempted = 0U;
    res->instructions_executed = 0U;
    res->instructions_blocked_by_budget = 0U;
    res->instructions_rejected_by_energy = 0U;
    res->virtual_cost = 0U;
    res->repro_hook_skipped_calls = 0U;
    res->throttled_by_execution_budget = 0U;
    res->_pad[0] = 0U;
    res->_pad[1] = 0U;
    res->_pad[2] = 0U;
    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        res->instruction_counts[op] = 0U;
        res->throttled_instruction_counts[op] = 0U;
        res->energy_rejected_instruction_counts[op] = 0U;
    }
}

static void kill_organism(pal_organism_t *org, uint32_t tick, pal_death_cause_t cause) {
    if (org->alive != 0U) {
        org->alive = 0U;
        org->death_tick = tick;
        org->death_cause = (uint8_t)cause;
    }
}

pal_status_t pal_interp_execute_tick(
    const pal_interp_config_t *cfg,
    const pal_exec_cost_profile_t *exec_profile,
    pal_organism_t *org,
    pal_genome_t *genome,
    pal_environment_t *env,
    pal_prng_t *rng,
    uint32_t tick,
    const pal_interp_hooks_t *hooks,
    pal_exec_result_t *out_result
) {
    pal_exec_result_t res;
    pal_status_t st;
    uint16_t budget;

    if (cfg == NULL || org == NULL || genome == NULL || env == NULL || rng == NULL || out_result == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    pal_exec_result_zero(&res);

    st = pal_interp_config_validate(cfg);
    if (st != PAL_OK) {
        return st;
    }
    if (exec_profile != NULL) {
        st = pal_exec_cost_profile_validate(exec_profile);
        if (st != PAL_OK) {
            return st;
        }
    }
    st = pal_env_config_validate(&env->config);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_organism_validate(org);
    if (st != PAL_OK) {
        return st;
    }
    if (org->alive == 0U) {
        *out_result = res;
        return PAL_OK;
    }
    if (!pal_env_in_bounds(env, (int32_t)org->grid_x, (int32_t)org->grid_y)) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    st = pal_genome_validate(genome, cfg->min_genome_length, cfg->max_genome_length);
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

    /* Reset per-tick flag only after all argument/state preconditions validate cleanly. */
    org->reproduced_this_tick = 0U;

    /* Basal metabolic upkeep for staying alive this tick. */
    if (cfg->basal_metabolic_cost > 0) {
        if (org->energy <= cfg->basal_metabolic_cost) {
            org->energy = 0;
            kill_organism(org, tick, PAL_DEATH_ENERGY_EXHAUSTED);
            *out_result = res;
            return PAL_OK;
        }
        org->energy -= cfg->basal_metabolic_cost;
    }

    if (org->permanently_halted == 0U) {
        budget = cfg->max_instructions_per_tick;
        while (budget > 0U && org->alive != 0U && org->permanently_halted == 0U) {
            uint16_t glen = genome->length;
            pal_instruction_t inst;
            const pal_insn_spec_t *spec;
            uint32_t vcost;
            uint32_t next_tick_vcost = 0U;
            uint32_t next_total_vcost = 0U;
            uint32_t next_exec_count = 0U;
            uint32_t advance = 1U;
            bool yield_tick = false;

            if (org->pc >= glen) {
                org->pc = (uint16_t)(org->pc % glen);
            }

            inst = genome->code[org->pc];
            st = pal_isa_validate_instruction(inst);
            if (st != PAL_OK) {
                *out_result = res;
                return st;
            }
            spec = pal_isa_get_spec(inst.opcode);
            if (spec == NULL) {
                *out_result = res;
                return PAL_ERR_INVALID_OPCODE;
            }

            vcost = (exec_profile != NULL) ? exec_profile->op_virtual_costs[inst.opcode]
                                           : (uint32_t)spec->virtual_cost;

            if (!pal_u32_add_checked(res.virtual_cost, vcost, &next_tick_vcost) ||
                !pal_u32_add_checked(org->virtual_cost_total, vcost, &next_total_vcost) ||
                !pal_u32_add_checked(org->execution_count, 1U, &next_exec_count)) {
                *out_result = res;
                return PAL_ERR_OVERFLOW;
            }

            res.instructions_attempted++;

            if (exec_profile != NULL && exec_profile->has_virtual_budget != 0U &&
                next_tick_vcost > exec_profile->virtual_budget_per_tick) {
                res.throttled_by_execution_budget = 1U;
                res.instructions_blocked_by_budget++;
                res.throttled_instruction_counts[inst.opcode]++;
                break;
            }

            if (org->energy < (int32_t)spec->energy_cost) {
                res.instructions_rejected_by_energy++;
                res.energy_rejected_instruction_counts[inst.opcode]++;
                org->energy = 0;
                kill_organism(org, tick, PAL_DEATH_ENERGY_EXHAUSTED);
                break;
            }

            org->energy -= (int32_t)spec->energy_cost;
            org->execution_count = next_exec_count;
            org->virtual_cost_total = next_total_vcost;
            res.instructions_executed++;
            res.virtual_cost = next_tick_vcost;
            res.instruction_counts[inst.opcode]++;
            budget--;

            switch ((pal_opcode_t)inst.opcode) {
                case PAL_OP_NOOP:
                    break;

                case PAL_OP_SENSE:
                    if (inst.operand == 0) {
                        const pal_cell_t *c = pal_env_cell_at_const(env, org->grid_x, org->grid_y);
                        if (c == NULL) {
                            *out_result = res;
                            return PAL_ERR_OUT_OF_BOUNDS;
                        }
                        org->r_sense = c->resources;
                    } else if (inst.operand == 1) {
                        const pal_cell_t *c = pal_env_cell_at_const(env, org->grid_x, org->grid_y);
                        if (c == NULL) {
                            *out_result = res;
                            return PAL_ERR_OUT_OF_BOUNDS;
                        }
                        org->r_sense = (int32_t)c->occupant_count;
                    } else if (inst.operand == 2) {
                        int32_t dir = 4;
                        st = pal_env_best_neighbor_direction(env, org->grid_x, org->grid_y, &dir);
                        if (st != PAL_OK) {
                            *out_result = res;
                            return st;
                        }
                        org->r_sense = dir;
                    } else {
                        org->r_sense = org->energy;
                    }
                    break;

                case PAL_OP_MOVE: {
                    int32_t dir = (inst.operand == 4)
                        ? ((org->r_sense < 4) ? org->r_sense : -1)
                        : (int32_t)inst.operand;
                    uint16_t nx = org->grid_x;
                    uint16_t ny = org->grid_y;
                    bool moved = false;
                    st = pal_env_move_occupant(
                        env, org->organism_id, org->genome_slot, org->grid_x, org->grid_y, dir, &nx, &ny, &moved
                    );
                    if (st != PAL_OK) {
                        *out_result = res;
                        return st;
                    }
                    org->grid_x = nx;
                    org->grid_y = ny;
                    break;
                }

                case PAL_OP_GATHER: {
                    int32_t want = (inst.operand == 0) ? env->config.max_gather_per_op : (int32_t)inst.operand;
                    int64_t room_64 = (int64_t)env->config.max_cargo_resources - (int64_t)org->stored_resources;
                    int32_t cargo_room = (room_64 > 0) ? (int32_t)room_64 : 0;
                    int32_t req = (want < cargo_room) ? want : cargo_room;
                    int32_t taken = 0;
                    int64_t next_cargo;
                    st = pal_env_harvest(env, org->grid_x, org->grid_y, req, &taken);
                    if (st != PAL_OK) {
                        *out_result = res;
                        return st;
                    }
                    next_cargo = (int64_t)org->stored_resources + (int64_t)taken;
                    if (next_cargo > (int64_t)INT32_MAX) {
                        *out_result = res;
                        return PAL_ERR_OVERFLOW;
                    }
                    org->stored_resources = (int32_t)next_cargo;
                    break;
                }

                case PAL_OP_METABOLIZE: {
                    int32_t want = (inst.operand == 0) ? org->stored_resources : (int32_t)inst.operand;
                    int32_t units = (want < org->stored_resources) ? want : org->stored_resources;
                    if (units > 0) {
                        int64_t gained = (int64_t)units * (int64_t)env->config.energy_per_resource;
                        int64_t next_e = (int64_t)org->energy + gained;
                        org->stored_resources -= units;
                        if (next_e > (int64_t)org->max_energy) {
                            next_e = (int64_t)org->max_energy;
                        }
                        org->energy = (int32_t)next_e;
                    }
                    break;
                }

                case PAL_OP_REPRODUCE:
                    if (hooks != NULL && hooks->repro_fn != NULL) {
                        st = hooks->repro_fn(
                            org, env, rng, tick, (uint8_t)((inst.operand == 1) ? 1U : 0U), hooks->user_ctx
                        );
                        if (st != PAL_OK) {
                            *out_result = res;
                            return st;
                        }
                    } else {
                        res.repro_hook_skipped_calls++;
                    }
                    break;

                case PAL_OP_MUTATE: {
                    pal_genome_t new_genome;
                    pal_mutate_result_t mres;
                    pal_mutation_event_buf_t *mbuf = (hooks != NULL) ? hooks->mutation_events : NULL;
                    pal_mutation_event_cb_t mcb = (hooks != NULL) ? hooks->mutation_cb : NULL;
                    void *mctx = (hooks != NULL) ? hooks->user_ctx : NULL;

                    st = pal_mutate_self(
                        genome,
                        (uint8_t)inst.operand,
                        org->pc,
                        tick,
                        cfg->min_genome_length,
                        cfg->max_genome_length,
                        rng,
                        &new_genome,
                        &mres,
                        mbuf,
                        mcb,
                        mctx
                    );
                    if (st != PAL_OK) {
                        *out_result = res;
                        return st;
                    }

                    if (new_genome.length > genome->length &&
                        hooks != NULL &&
                        hooks->growth_check_fn != NULL &&
                        !hooks->growth_check_fn(genome->length, new_genome.length, hooks->user_ctx)) {
                        if (hooks->on_mem_fail_fn != NULL) {
                            hooks->on_mem_fail_fn(hooks->user_ctx);
                        }
                    } else {
                        st = pal_genome_copy(genome, &new_genome);
                        if (st != PAL_OK) {
                            *out_result = res;
                            return st;
                        }
                        st = pal_mutate_apply_counters(org, mres.events_emitted, false);
                        if (st != PAL_OK) {
                            *out_result = res;
                            return st;
                        }
                    }
                    break;
                }

                case PAL_OP_SKIP_IF: {
                    bool cond = false;
                    if (inst.operand == 0) {
                        cond = (org->r_sense == 0);
                    } else if (inst.operand == 1) {
                        cond = (org->r_sense > 0);
                    } else if (inst.operand == 2) {
                        cond = (org->stored_resources == 0);
                    } else if (inst.operand == 3) {
                        cond = (org->energy >= cfg->reproduction_energy_threshold);
                    }
                    if (cond) {
                        advance = 2U;
                    }
                    break;
                }

                case PAL_OP_WAIT:
                    yield_tick = true;
                    break;

                case PAL_OP_HALT:
                    if (inst.operand == 0) {
                        org->pc = 0U;
                        advance = 0U;
                        yield_tick = true;
                    } else {
                        org->permanently_halted = 1U;
                        advance = 0U;
                        yield_tick = true;
                    }
                    break;

                default:
                    *out_result = res;
                    return PAL_ERR_INVALID_OPCODE;
            }

            if (advance > 0U && genome->length > 0U) {
                org->pc = (uint16_t)(((uint32_t)org->pc + advance) % (uint32_t)genome->length);
            }

            if (org->energy <= 0) {
                org->energy = 0;
                kill_organism(org, tick, PAL_DEATH_ENERGY_EXHAUSTED);
                break;
            }

            if (yield_tick) {
                break;
            }
        }
    }

    if (org->alive != 0U) {
        if (org->age == UINT32_MAX) {
            *out_result = res;
            return PAL_ERR_OVERFLOW;
        }
        org->age += 1U;
        if (org->age >= org->max_lifespan) {
            kill_organism(org, tick, PAL_DEATH_LIFESPAN_REACHED);
        }
    }

    *out_result = res;
    return PAL_OK;
}
