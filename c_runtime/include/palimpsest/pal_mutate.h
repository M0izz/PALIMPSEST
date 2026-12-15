#ifndef PALIMPSEST_PAL_MUTATE_H
#define PALIMPSEST_PAL_MUTATE_H

#include "pal_genome.h"
#include "pal_isa.h"
#include "pal_limits.h"
#include "pal_organism.h"
#include "pal_prng.h"
#include "pal_types.h"

/*
 * Bounded C99 mutation engine matching src/palimpsest/mutation.py and
 * src/palimpsest/instruction_set.py (random_instruction) under PAL_PRNG_PCG32_V1.
 *
 * Maximum theoretical events per single mutate_genome() pass:
 * PAL_MAX_GENOME_LEN locus substitutions + 1 insert + 1 delete = 66 events.
 */
#define PAL_MAX_MUTATION_EVENTS (PAL_MAX_GENOME_LEN + 2U)

typedef enum {
    PAL_MUT_SOURCE_INHERITED = 0,
    PAL_MUT_SOURCE_SELF = 1
} pal_mutation_source_t;

typedef enum {
    PAL_MUT_OP_SUBSTITUTE = 0,
    PAL_MUT_OP_INSERT = 1,
    PAL_MUT_OP_DELETE = 2
} pal_mutation_op_t;

typedef enum {
    PAL_SELF_MUTATE_RANDOM_SUB = 0,
    PAL_SELF_MUTATE_OPERAND_TWEAK = 1,
    PAL_SELF_MUTATE_NEXT_SLOT = 2
} pal_self_mutate_mode_t;

typedef struct {
    uint32_t          tick;
    uint16_t          index;
    uint16_t          sequence;
    uint8_t           source;
    uint8_t           op_type;
    uint8_t           has_old;
    uint8_t           has_new;
    pal_instruction_t old_inst;
    pal_instruction_t new_inst;
} pal_mutation_event_t;

typedef void (*pal_mutation_event_cb_t)(const pal_mutation_event_t *event, void *user_ctx);

/*
 * Explicit fixed-capacity event trace buffer.
 * When `count >= capacity`, additional events do NOT overwrite earlier entries:
 * `overflowed` is set to 1 and `dropped_count` is incremented, while mutation
 * execution and counters continue identically without telemetry observer effect.
 */
typedef struct {
    pal_mutation_event_t *events;
    uint16_t              capacity;
    uint16_t              count;
    uint16_t              dropped_count;
    uint8_t               overflowed;
    uint8_t               _pad;
} pal_mutation_event_buf_t;

typedef struct {
    uint64_t mutation_rate_q32; /* Q0.32 threshold in [0, PAL_Q32_ONE] */
    uint32_t tick;
    uint16_t min_length;
    uint16_t max_length;
    uint8_t  source;            /* pal_mutation_source_t */
    uint8_t  allow_indel;       /* 0 = substitutions only, 1 = allow insert/delete */
    uint8_t  _pad[6];
} pal_mutate_config_t;

typedef struct {
    uint16_t events_emitted;
    uint16_t events_changed_instruction;
    uint16_t substitution_count;
    uint16_t insertion_count;
    uint16_t deletion_count;
    uint16_t substitution_retries;
    uint8_t  genome_changed;
    uint8_t  insert_blocked_max_len;
    uint8_t  delete_blocked_min_len;
    uint8_t  _pad;
} pal_mutate_result_t;

void pal_mutate_config_default(pal_mutate_config_t *cfg);
pal_status_t pal_mutate_config_validate(const pal_mutate_config_t *cfg);

void pal_mutation_event_buf_init(
    pal_mutation_event_buf_t *buf,
    pal_mutation_event_t *storage,
    uint16_t capacity
);

/*
 * Sample one validated random instruction matching Python random_instruction():
 *   1. op_idx = pal_prng_below(rng, PAL_NUM_OPCODES)
 *   2. operand = pal_prng_range_i32(rng, spec->min_operand, spec->max_operand)
 */
pal_status_t pal_mutate_random_instruction(pal_prng_t *rng, pal_instruction_t *out_inst);

/*
 * Probabilistic substitution/insertion/deletion matching Python mutate_genome().
 * Pre-validates all inputs before touching PRNG, output genome, or event_buf.
 */
pal_status_t pal_mutate_genome(
    const pal_genome_t *in_genome,
    const pal_mutate_config_t *cfg,
    pal_prng_t *rng,
    pal_genome_t *out_genome,
    pal_mutate_result_t *out_result,
    pal_mutation_event_buf_t *event_buf,
    pal_mutation_event_cb_t cb,
    void *cb_ctx
);

/*
 * Explicit MUTATE instruction mutation matching Python apply_self_mutation().
 * mode: 0=random sub, 1=operand tweak (with fixed-operand sub fallback), 2=next slot sub.
 */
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
);

/* Apply emitted mutation event counts safely to pal_organism_t without reproduction/VM logic. */
pal_status_t pal_mutate_apply_counters(
    pal_organism_t *org,
    uint16_t events_emitted,
    bool is_inherited
);

#endif /* PALIMPSEST_PAL_MUTATE_H */
