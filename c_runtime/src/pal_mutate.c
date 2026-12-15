#include "palimpsest/pal_mutate.h"

void pal_mutate_config_default(pal_mutate_config_t *cfg) {
    uint64_t rate_q32 = UINT64_C(0);
    if (cfg == NULL) {
        return;
    }
    (void)pal_prob_thresh_from_ppm(UINT32_C(50000), &rate_q32);
    cfg->mutation_rate_q32 = rate_q32;
    cfg->tick = UINT32_C(0);
    cfg->min_length = (uint16_t)PAL_MIN_GENOME_LEN;
    cfg->max_length = (uint16_t)PAL_MAX_GENOME_LEN;
    cfg->source = (uint8_t)PAL_MUT_SOURCE_INHERITED;
    cfg->allow_indel = UINT8_C(1);
    cfg->_pad[0] = 0U;
    cfg->_pad[1] = 0U;
    cfg->_pad[2] = 0U;
    cfg->_pad[3] = 0U;
    cfg->_pad[4] = 0U;
    cfg->_pad[5] = 0U;
}

pal_status_t pal_mutate_config_validate(const pal_mutate_config_t *cfg) {
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (cfg->mutation_rate_q32 > PAL_Q32_ONE) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->min_length < (uint16_t)PAL_MIN_GENOME_LEN ||
        cfg->max_length < cfg->min_length ||
        cfg->max_length > (uint16_t)PAL_MAX_GENOME_LEN) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->source != (uint8_t)PAL_MUT_SOURCE_INHERITED &&
        cfg->source != (uint8_t)PAL_MUT_SOURCE_SELF) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->allow_indel > UINT8_C(1)) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

void pal_mutation_event_buf_init(
    pal_mutation_event_buf_t *buf,
    pal_mutation_event_t *storage,
    uint16_t capacity
) {
    if (buf == NULL) {
        return;
    }
    buf->events = storage;
    buf->capacity = capacity;
    buf->count = 0U;
    buf->dropped_count = 0U;
    buf->overflowed = 0U;
    buf->_pad = 0U;
}

static pal_status_t validate_event_buf(const pal_mutation_event_buf_t *buf) {
    if (buf == NULL) {
        return PAL_OK;
    }
    if (buf->capacity > 0U && buf->events == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (buf->count > buf->capacity) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

static void zero_result(pal_mutate_result_t *res) {
    res->events_emitted = 0U;
    res->events_changed_instruction = 0U;
    res->substitution_count = 0U;
    res->insertion_count = 0U;
    res->deletion_count = 0U;
    res->substitution_retries = 0U;
    res->genome_changed = 0U;
    res->insert_blocked_max_len = 0U;
    res->delete_blocked_min_len = 0U;
    res->_pad = 0U;
}

static void stage_or_emit_event(
    const pal_mutation_event_t *ev,
    pal_mutation_event_t *staged,
    size_t staged_cap,
    size_t *staged_count
) {
    if (staged != NULL && staged_count != NULL && *staged_count < staged_cap) {
        staged[*staged_count] = *ev;
        (*staged_count)++;
    }
}

static void commit_events(
    const pal_mutation_event_t *staged,
    size_t staged_count,
    pal_mutation_event_buf_t *event_buf,
    pal_mutation_event_cb_t cb,
    void *cb_ctx
) {
    size_t i;
    for (i = 0U; i < staged_count; ++i) {
        if (event_buf != NULL) {
            if (event_buf->count < event_buf->capacity) {
                event_buf->events[event_buf->count] = staged[i];
                event_buf->count++;
            } else {
                event_buf->overflowed = 1U;
                if (event_buf->dropped_count < UINT16_MAX) {
                    event_buf->dropped_count++;
                }
            }
        }
        if (cb != NULL) {
            cb(&staged[i], cb_ctx);
        }
    }
}

pal_status_t pal_mutate_random_instruction(pal_prng_t *rng, pal_instruction_t *out_inst) {
    uint32_t op_u32 = 0U;
    const pal_insn_spec_t *spec;
    int32_t operand = 0;
    pal_status_t st;

    if (rng == NULL || out_inst == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    st = pal_prng_below_checked(rng, (uint32_t)PAL_NUM_OPCODES, &op_u32);
    if (st != PAL_OK) {
        return st;
    }
    spec = pal_isa_get_spec((uint8_t)op_u32);
    if (spec == NULL) {
        return PAL_ERR_INVALID_OPCODE;
    }
    st = pal_prng_range_i32(rng, (int32_t)spec->min_operand, (int32_t)spec->max_operand, &operand);
    if (st != PAL_OK) {
        return st;
    }

    out_inst->opcode = (uint8_t)op_u32;
    out_inst->operand = (int8_t)operand;
    return pal_isa_validate_instruction(*out_inst);
}

static pal_status_t do_substitute(
    pal_genome_t *seq,
    pal_prng_t *rng,
    uint32_t tick,
    uint8_t source,
    bool has_explicit_index,
    uint32_t explicit_index,
    pal_mutate_result_t *res,
    pal_mutation_event_t *staged,
    size_t staged_cap,
    size_t *staged_count
) {
    uint32_t idx_u32 = 0U;
    uint16_t idx;
    pal_instruction_t old_inst;
    pal_instruction_t new_inst;
    pal_mutation_event_t ev;
    pal_status_t st;

    if (has_explicit_index) {
        idx = (uint16_t)(explicit_index % (uint32_t)seq->length);
    } else {
        st = pal_prng_below_checked(rng, (uint32_t)seq->length, &idx_u32);
        if (st != PAL_OK) {
            return st;
        }
        idx = (uint16_t)idx_u32;
    }

    old_inst = seq->code[idx];
    st = pal_mutate_random_instruction(rng, &new_inst);
    if (st != PAL_OK) {
        return st;
    }
    if (pal_isa_instructions_equal(new_inst, old_inst)) {
        res->substitution_retries++;
        st = pal_mutate_random_instruction(rng, &new_inst);
        if (st != PAL_OK) {
            return st;
        }
    }

    seq->code[idx] = new_inst;

    ev.tick = tick;
    ev.index = idx;
    ev.sequence = res->events_emitted;
    ev.source = source;
    ev.op_type = (uint8_t)PAL_MUT_OP_SUBSTITUTE;
    ev.has_old = 1U;
    ev.has_new = 1U;
    ev.old_inst = old_inst;
    ev.new_inst = new_inst;

    res->events_emitted++;
    res->substitution_count++;
    if (!pal_isa_instructions_equal(old_inst, new_inst)) {
        res->events_changed_instruction++;
    }
    stage_or_emit_event(&ev, staged, staged_cap, staged_count);
    return PAL_OK;
}

static pal_status_t do_operand_tweak(
    pal_genome_t *seq,
    pal_prng_t *rng,
    uint32_t tick,
    uint8_t source,
    pal_mutate_result_t *res,
    pal_mutation_event_t *staged,
    size_t staged_cap,
    size_t *staged_count
) {
    uint32_t idx_u32 = 0U;
    uint32_t choice_u32 = 0U;
    uint16_t idx;
    pal_instruction_t old_inst;
    pal_instruction_t new_inst;
    const pal_insn_spec_t *spec;
    int32_t span;
    int32_t delta;
    int32_t rel;
    int32_t new_op;
    pal_mutation_event_t ev;
    pal_status_t st;

    st = pal_prng_below_checked(rng, (uint32_t)seq->length, &idx_u32);
    if (st != PAL_OK) {
        return st;
    }
    idx = (uint16_t)idx_u32;
    old_inst = seq->code[idx];
    spec = pal_isa_get_spec(old_inst.opcode);
    if (spec == NULL) {
        return PAL_ERR_INVALID_OPCODE;
    }

    if (spec->min_operand == spec->max_operand) {
        return do_substitute(
            seq, rng, tick, source, true, (uint32_t)idx, res, staged, staged_cap, staged_count
        );
    }

    /* Matches Python rng.choice((-1, 1)): below(2), 0 -> -1, 1 -> +1. */
    st = pal_prng_below_checked(rng, UINT32_C(2), &choice_u32);
    if (st != PAL_OK) {
        return st;
    }
    delta = (choice_u32 == 0U) ? -1 : 1;
    span = ((int32_t)spec->max_operand - (int32_t)spec->min_operand) + 1;
    /* Add `span` before `%` so C signed remainder matches Python's positive floor modulo. */
    rel = ((int32_t)old_inst.operand - (int32_t)spec->min_operand) + delta + span;
    new_op = (int32_t)spec->min_operand + (rel % span);

    new_inst.opcode = old_inst.opcode;
    new_inst.operand = (int8_t)new_op;
    st = pal_isa_validate_instruction(new_inst);
    if (st != PAL_OK) {
        return st;
    }

    seq->code[idx] = new_inst;

    ev.tick = tick;
    ev.index = idx;
    ev.sequence = res->events_emitted;
    ev.source = source;
    ev.op_type = (uint8_t)PAL_MUT_OP_SUBSTITUTE;
    ev.has_old = 1U;
    ev.has_new = 1U;
    ev.old_inst = old_inst;
    ev.new_inst = new_inst;

    res->events_emitted++;
    res->substitution_count++;
    if (!pal_isa_instructions_equal(old_inst, new_inst)) {
        res->events_changed_instruction++;
    }
    stage_or_emit_event(&ev, staged, staged_cap, staged_count);
    return PAL_OK;
}

pal_status_t pal_mutate_genome(
    const pal_genome_t *in_genome,
    const pal_mutate_config_t *cfg,
    pal_prng_t *rng,
    pal_genome_t *out_genome,
    pal_mutate_result_t *out_result,
    pal_mutation_event_buf_t *event_buf,
    pal_mutation_event_cb_t cb,
    void *cb_ctx
) {
    pal_genome_t work;
    pal_prng_t work_rng;
    pal_mutate_result_t res;
    pal_mutation_event_t staged[PAL_MAX_MUTATION_EVENTS];
    size_t staged_count = 0U;
    pal_status_t st;
    uint16_t orig_len;
    uint16_t idx;
    bool hit = false;

    if (in_genome == NULL || cfg == NULL || rng == NULL || out_genome == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_mutate_config_validate(cfg);
    if (st != PAL_OK) {
        return st;
    }
    st = pal_genome_validate(in_genome, cfg->min_length, cfg->max_length);
    if (st != PAL_OK) {
        return st;
    }
    st = validate_event_buf(event_buf);
    if (st != PAL_OK) {
        return st;
    }

    zero_result(&res);
    st = pal_genome_copy(&work, in_genome);
    if (st != PAL_OK) {
        return st;
    }

    if (cfg->mutation_rate_q32 == UINT64_C(0)) {
        st = pal_genome_copy(out_genome, &work);
        if (st != PAL_OK) {
            return st;
        }
        if (out_result != NULL) {
            *out_result = res;
        }
        return PAL_OK;
    }

    work_rng = *rng;
    orig_len = work.length;

    /* Pass 1: Per-locus substitution over original genome positions 0..orig_len-1. */
    for (idx = 0U; idx < orig_len; ++idx) {
        st = pal_prng_bernoulli_q32_checked(&work_rng, cfg->mutation_rate_q32, &hit);
        if (st != PAL_OK) {
            return st;
        }
        if (hit) {
            st = do_substitute(
                &work, &work_rng, cfg->tick, cfg->source, true, (uint32_t)idx,
                &res, staged, PAL_MAX_MUTATION_EVENTS, &staged_count
            );
            if (st != PAL_OK) {
                return st;
            }
        }
    }

    if (cfg->allow_indel != 0U) {
        /* Pass 2: Insertion (short-circuits with 0 RNG draws if work.length >= max_length). */
        if (work.length < cfg->max_length) {
            st = pal_prng_bernoulli_q32_checked(&work_rng, cfg->mutation_rate_q32, &hit);
            if (st != PAL_OK) {
                return st;
            }
            if (hit) {
                int32_t ins_idx_i32 = 0;
                uint16_t ins_idx;
                uint16_t move_i;
                pal_instruction_t new_inst;
                pal_mutation_event_t ev;

                st = pal_prng_range_i32(&work_rng, 0, (int32_t)work.length, &ins_idx_i32);
                if (st != PAL_OK) {
                    return st;
                }
                ins_idx = (uint16_t)ins_idx_i32;

                st = pal_mutate_random_instruction(&work_rng, &new_inst);
                if (st != PAL_OK) {
                    return st;
                }

                for (move_i = work.length; move_i > ins_idx; --move_i) {
                    work.code[move_i] = work.code[move_i - 1U];
                }
                work.code[ins_idx] = new_inst;
                work.length++;

                ev.tick = cfg->tick;
                ev.index = ins_idx;
                ev.sequence = res.events_emitted;
                ev.source = cfg->source;
                ev.op_type = (uint8_t)PAL_MUT_OP_INSERT;
                ev.has_old = 0U;
                ev.has_new = 1U;
                ev.old_inst.opcode = (uint8_t)PAL_OP_NOOP;
                ev.old_inst.operand = 0;
                ev.new_inst = new_inst;

                res.events_emitted++;
                res.events_changed_instruction++;
                res.insertion_count++;
                stage_or_emit_event(&ev, staged, PAL_MAX_MUTATION_EVENTS, &staged_count);
            }
        } else {
            res.insert_blocked_max_len = 1U;
        }

        /* Pass 3: Deletion evaluated against post-insertion length. */
        if (work.length > cfg->min_length) {
            st = pal_prng_bernoulli_q32_checked(&work_rng, cfg->mutation_rate_q32, &hit);
            if (st != PAL_OK) {
                return st;
            }
            if (hit) {
                uint32_t del_idx_u32 = 0U;
                uint16_t del_idx;
                uint16_t move_i;
                pal_instruction_t old_inst;
                pal_mutation_event_t ev;

                st = pal_prng_below_checked(&work_rng, (uint32_t)work.length, &del_idx_u32);
                if (st != PAL_OK) {
                    return st;
                }
                del_idx = (uint16_t)del_idx_u32;
                old_inst = work.code[del_idx];

                for (move_i = del_idx; (uint32_t)move_i + 1U < (uint32_t)work.length; ++move_i) {
                    work.code[move_i] = work.code[move_i + 1U];
                }
                work.length--;
                work.code[work.length].opcode = (uint8_t)PAL_OP_NOOP;
                work.code[work.length].operand = 0;

                ev.tick = cfg->tick;
                ev.index = del_idx;
                ev.sequence = res.events_emitted;
                ev.source = cfg->source;
                ev.op_type = (uint8_t)PAL_MUT_OP_DELETE;
                ev.has_old = 1U;
                ev.has_new = 0U;
                ev.old_inst = old_inst;
                ev.new_inst.opcode = (uint8_t)PAL_OP_NOOP;
                ev.new_inst.operand = 0;

                res.events_emitted++;
                res.events_changed_instruction++;
                res.deletion_count++;
                stage_or_emit_event(&ev, staged, PAL_MAX_MUTATION_EVENTS, &staged_count);
            }
        } else {
            res.delete_blocked_min_len = 1U;
        }
    }

    st = pal_genome_validate(&work, cfg->min_length, cfg->max_length);
    if (st != PAL_OK) {
        return st;
    }

    res.genome_changed = pal_genome_equal(in_genome, &work) ? UINT8_C(0) : UINT8_C(1);
    *rng = work_rng;
    st = pal_genome_copy(out_genome, &work);
    if (st != PAL_OK) {
        return st;
    }
    commit_events(staged, staged_count, event_buf, cb, cb_ctx);
    if (out_result != NULL) {
        *out_result = res;
    }
    return PAL_OK;
}

pal_status_t pal_mutate_self(
    const pal_genome_t *in_genome,
    uint8_t mode,
    uint16_t pc,
    uint32_t tick,
    uint16_t min_length,
    uint16_t max_length,
    pal_prng_t *rng,
    pal_genome_t *out_genome,
    pal_mutate_result_t *out_result,
    pal_mutation_event_buf_t *event_buf,
    pal_mutation_event_cb_t cb,
    void *cb_ctx
) {
    pal_genome_t work;
    pal_prng_t work_rng;
    pal_mutate_result_t res;
    pal_mutation_event_t staged[1];
    size_t staged_count = 0U;
    pal_status_t st;

    if (in_genome == NULL || rng == NULL || out_genome == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (mode > (uint8_t)PAL_SELF_MUTATE_NEXT_SLOT) {
        return PAL_ERR_INVALID_ARG;
    }
    st = pal_genome_validate(in_genome, min_length, max_length);
    if (st != PAL_OK) {
        return st;
    }
    st = validate_event_buf(event_buf);
    if (st != PAL_OK) {
        return st;
    }

    zero_result(&res);
    st = pal_genome_copy(&work, in_genome);
    if (st != PAL_OK) {
        return st;
    }

    work_rng = *rng;

    if (mode == (uint8_t)PAL_SELF_MUTATE_RANDOM_SUB) {
        st = do_substitute(
            &work, &work_rng, tick, (uint8_t)PAL_MUT_SOURCE_SELF,
            false, 0U, &res, staged, 1U, &staged_count
        );
    } else if (mode == (uint8_t)PAL_SELF_MUTATE_OPERAND_TWEAK) {
        st = do_operand_tweak(
            &work, &work_rng, tick, (uint8_t)PAL_MUT_SOURCE_SELF,
            &res, staged, 1U, &staged_count
        );
    } else {
        uint32_t next_idx = ((uint32_t)pc + 1U) % (uint32_t)work.length;
        st = do_substitute(
            &work, &work_rng, tick, (uint8_t)PAL_MUT_SOURCE_SELF,
            true, next_idx, &res, staged, 1U, &staged_count
        );
    }
    if (st != PAL_OK) {
        return st;
    }

    st = pal_genome_validate(&work, min_length, max_length);
    if (st != PAL_OK) {
        return st;
    }

    res.genome_changed = pal_genome_equal(in_genome, &work) ? UINT8_C(0) : UINT8_C(1);
    *rng = work_rng;
    st = pal_genome_copy(out_genome, &work);
    if (st != PAL_OK) {
        return st;
    }
    commit_events(staged, staged_count, event_buf, cb, cb_ctx);
    if (out_result != NULL) {
        *out_result = res;
    }
    return PAL_OK;
}

pal_status_t pal_mutate_apply_counters(
    pal_organism_t *org,
    uint16_t events_emitted,
    bool is_inherited
) {
    uint32_t next_mut_count = 0U;
    if (org == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (!pal_u32_add_checked(org->mutation_count, (uint32_t)events_emitted, &next_mut_count)) {
        return PAL_ERR_OVERFLOW;
    }
    if (is_inherited) {
        uint32_t next_inh = (uint32_t)org->inherited_mutation_count + (uint32_t)events_emitted;
        if (next_inh > (uint32_t)UINT16_MAX) {
            return PAL_ERR_OVERFLOW;
        }
        org->inherited_mutation_count = (uint16_t)next_inh;
    }
    org->mutation_count = next_mut_count;
    return PAL_OK;
}
