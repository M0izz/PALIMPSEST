#ifndef PALIMPSEST_PAL_INTERP_H
#define PALIMPSEST_PAL_INTERP_H

#include "pal_env.h"
#include "pal_genome.h"
#include "pal_isa.h"
#include "pal_limits.h"
#include "pal_mutate.h"
#include "pal_organism.h"
#include "pal_prng.h"
#include "pal_types.h"

/*
 * Freestanding C99 virtual machine interpreter matching src/palimpsest/interpreter.py.
 * Executes up to `max_instructions_per_tick` instructions for one organism per tick.
 * Does NOT implement reproduction or simulation scheduling; REPRODUCE uses an optional hook.
 */

typedef struct {
    uint32_t op_virtual_costs[PAL_NUM_OPCODES];
    uint32_t virtual_budget_per_tick;
    uint8_t  has_virtual_budget;
    uint8_t  _pad[3];
} pal_exec_cost_profile_t;

typedef struct {
    uint16_t max_instructions_per_tick;
    uint16_t min_genome_length;
    uint16_t max_genome_length;
    uint16_t _pad0;
    int32_t  basal_metabolic_cost;
    int32_t  reproduction_energy_threshold;
} pal_interp_config_t;

typedef struct {
    uint32_t instructions_attempted;
    uint32_t instructions_executed;
    uint32_t instructions_blocked_by_budget;
    uint32_t instructions_rejected_by_energy;
    uint32_t virtual_cost;
    uint32_t instruction_counts[PAL_NUM_OPCODES];
    uint32_t throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t energy_rejected_instruction_counts[PAL_NUM_OPCODES];
    uint32_t repro_hook_skipped_calls;
    uint8_t  throttled_by_execution_budget;
    uint8_t  _pad[3];
} pal_exec_result_t;

typedef pal_status_t (*pal_interp_repro_fn)(
    pal_organism_t *parent,
    pal_environment_t *env,
    pal_prng_t *rng,
    uint32_t tick,
    uint8_t prefer_adjacent,
    void *user_ctx
);

typedef bool (*pal_interp_growth_check_fn)(
    uint16_t old_len,
    uint16_t new_len,
    void *user_ctx
);

typedef void (*pal_interp_mem_fail_fn)(void *user_ctx);

typedef struct {
    pal_interp_repro_fn        repro_fn;
    pal_interp_growth_check_fn growth_check_fn;
    pal_interp_mem_fail_fn     on_mem_fail_fn;
    pal_mutation_event_buf_t  *mutation_events;
    pal_mutation_event_cb_t    mutation_cb;
    void                      *user_ctx;
} pal_interp_hooks_t;

void pal_exec_cost_profile_reference(pal_exec_cost_profile_t *prof);
void pal_exec_cost_profile_asymmetric(pal_exec_cost_profile_t *prof, uint32_t budget_per_tick);
void pal_exec_cost_profile_uniform_capped(
    pal_exec_cost_profile_t *prof,
    uint32_t uniform_op_cost,
    uint32_t budget_per_tick
);
pal_status_t pal_exec_cost_profile_validate(const pal_exec_cost_profile_t *prof);

void pal_interp_config_default(pal_interp_config_t *cfg);
pal_status_t pal_interp_config_validate(const pal_interp_config_t *cfg);
void pal_exec_result_zero(pal_exec_result_t *res);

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
);

#endif /* PALIMPSEST_PAL_INTERP_H */
