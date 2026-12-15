#include <stddef.h>
#include "palimpsest/pal_limits.h"
#include "palimpsest/pal_types.h"
#include "palimpsest/pal_prng.h"
#include "palimpsest/pal_isa.h"
#include "palimpsest/pal_genome.h"
#include "palimpsest/pal_organism.h"
#include "palimpsest/pal_mutate.h"
#include "emu_uart.h"

#define PAL_MUT_REPORT_MAGIC UINT32_C(0x50414C33) /* "PAL3" */
#define PAL_MUT_NUM_FIXTURES 16U

typedef struct {
    uint16_t             out_len;
    uint16_t             events_emitted;
    uint16_t             events_changed;
    uint16_t             sub_count;
    uint16_t             ins_count;
    uint16_t             del_count;
    uint16_t             sub_retries;
    uint16_t             rng_words_consumed;
    uint8_t              genome_changed;
    uint8_t              insert_blocked;
    uint8_t              delete_blocked;
    uint8_t              buf_overflowed;
    uint16_t             buf_count;
    uint16_t             buf_dropped;
    uint64_t             rng_state;
    uint64_t             rng_inc;
    uint8_t              out_ops[PAL_MAX_GENOME_LEN];
    int8_t               out_opnds[PAL_MAX_GENOME_LEN];
    pal_mutation_event_t events[PAL_MAX_MUTATION_EVENTS];
} pal_mut_fixture_snap_t;

typedef struct {
    uint32_t               magic;
    uint32_t               tests_run;
    uint32_t               tests_passed;
    uint32_t               tests_failed;
    uint32_t               first_fail_line;
    uint32_t               struct_sizes[4];
    uint32_t               invalid_genome_status;
    uint32_t               invalid_cfg_status;
    uint32_t               invalid_mode_status;
    uint32_t               _pad;
    pal_mut_fixture_snap_t fixtures[PAL_MUT_NUM_FIXTURES];
} pal_mut_report_t;

volatile pal_mut_report_t g_pal_mut_report;

static void check(bool cond, const char *name, uint32_t line) {
    g_pal_mut_report.tests_run++;
    if (cond) {
        g_pal_mut_report.tests_passed++;
        emu_uart_puts("PASS ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    } else {
        g_pal_mut_report.tests_failed++;
        if (g_pal_mut_report.first_fail_line == 0U) {
            g_pal_mut_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    }
}

#define CHECK(cond, name) check((cond), (name), (uint32_t)__LINE__)

static uint16_t count_rng_steps(pal_prng_t before, pal_prng_t after) {
    uint16_t steps = 0U;
    if (before.inc != after.inc) {
        return UINT16_MAX;
    }
    while (before.state != after.state && steps < UINT16_C(2048)) {
        (void)pal_prng_next_u32(&before);
        steps++;
    }
    return (before.state == after.state) ? steps : UINT16_MAX;
}

static void fill_snapshot(
    size_t idx,
    const pal_genome_t *out_g,
    const pal_mutate_result_t *res,
    const pal_mutation_event_buf_t *buf,
    pal_prng_t pre_rng,
    pal_prng_t post_rng
) {
    volatile pal_mut_fixture_snap_t *s = &g_pal_mut_report.fixtures[idx];
    uint16_t i;
    s->out_len = out_g->length;
    s->events_emitted = res->events_emitted;
    s->events_changed = res->events_changed_instruction;
    s->sub_count = res->substitution_count;
    s->ins_count = res->insertion_count;
    s->del_count = res->deletion_count;
    s->sub_retries = res->substitution_retries;
    s->rng_words_consumed = count_rng_steps(pre_rng, post_rng);
    s->genome_changed = res->genome_changed;
    s->insert_blocked = res->insert_blocked_max_len;
    s->delete_blocked = res->delete_blocked_min_len;
    s->buf_overflowed = buf->overflowed;
    s->buf_count = buf->count;
    s->buf_dropped = buf->dropped_count;
    s->rng_state = post_rng.state;
    s->rng_inc = post_rng.inc;
    for (i = 0U; i < out_g->length; ++i) {
        s->out_ops[i] = out_g->code[i].opcode;
        s->out_opnds[i] = out_g->code[i].operand;
    }
    for (i = 0U; i < buf->count; ++i) {
        s->events[i].tick = buf->events[i].tick;
        s->events[i].index = buf->events[i].index;
        s->events[i].sequence = buf->events[i].sequence;
        s->events[i].source = buf->events[i].source;
        s->events[i].op_type = buf->events[i].op_type;
        s->events[i].has_old = buf->events[i].has_old;
        s->events[i].has_new = buf->events[i].has_new;
        s->events[i].old_inst = buf->events[i].old_inst;
        s->events[i].new_inst = buf->events[i].new_inst;
    }
}

typedef struct {
    uint16_t cb_calls;
    uint16_t last_seq;
} cb_trace_t;

static void test_cb(const pal_mutation_event_t *ev, void *ctx) {
    cb_trace_t *t = (cb_trace_t *)ctx;
    (void)ev;
    if (t != NULL) {
        t->last_seq = ev->sequence;
        t->cb_calls++;
    }
}

static void init_64_forager(pal_genome_t *g) {
    pal_genome_t base;
    pal_instruction_t insns[PAL_MAX_GENOME_LEN];
    size_t i;
    (void)pal_genome_init_default_forager(&base);
    for (i = 0U; i < (size_t)PAL_MAX_GENOME_LEN; ++i) {
        insns[i] = base.code[i % base.length];
    }
    (void)pal_genome_init(g, insns, PAL_MAX_GENOME_LEN, PAL_MIN_GENOME_LEN, PAL_MAX_GENOME_LEN);
}

int main(void) {
    pal_genome_t g_forager;
    pal_genome_t g_out;
    pal_genome_t g_in;
    pal_prng_t rng;
    pal_prng_t pre_rng;
    pal_prng_t saved_rng;
    pal_mutate_config_t cfg;
    pal_mutate_result_t res;
    pal_mutation_event_t ev_arr[PAL_MAX_MUTATION_EVENTS];
    pal_mutation_event_buf_t ev_buf;
    pal_status_t st;
    uint64_t q32 = UINT64_C(0);

    g_pal_mut_report.magic = PAL_MUT_REPORT_MAGIC;
    g_pal_mut_report.tests_run = 0U;
    g_pal_mut_report.tests_passed = 0U;
    g_pal_mut_report.tests_failed = 0U;
    g_pal_mut_report.first_fail_line = 0U;

    g_pal_mut_report.struct_sizes[0] = (uint32_t)sizeof(pal_mutation_event_t);
    g_pal_mut_report.struct_sizes[1] = (uint32_t)sizeof(pal_mutation_event_buf_t);
    g_pal_mut_report.struct_sizes[2] = (uint32_t)sizeof(pal_mutate_config_t);
    g_pal_mut_report.struct_sizes[3] = (uint32_t)sizeof(pal_mutate_result_t);

    emu_uart_puts("PALIMPSEST M2.1.1 C99 Mutation Engine Tests\n");

    CHECK(sizeof(pal_mutation_event_t) == 16U, "sizeof_event_16");
    CHECK(sizeof(pal_mutation_event_buf_t) == 12U, "sizeof_event_buf_12");
    CHECK(sizeof(pal_mutate_config_t) == 24U, "sizeof_config_24");
    CHECK(sizeof(pal_mutate_result_t) == 16U, "sizeof_result_16");

    (void)pal_genome_init_default_forager(&g_forager);

    /* F0 (Fixture 1): rate = 0 -> exact copy, 0 events, 0 RNG draws */
    pal_mutate_config_default(&cfg);
    cfg.mutation_rate_q32 = UINT64_C(0);
    cfg.tick = 4U;
    pal_prng_seed(&rng, UINT64_C(42));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && pal_genome_equal(&g_forager, &g_out), "fix1_rate0_copy");
    CHECK(res.events_emitted == 0U && rng.state == pre_rng.state, "fix1_rate0_zero_draws");
    fill_snapshot(0U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F1 (Fixture 2): substitution only (allow_indel = 0, rate = 50% ppm) */
    pal_mutate_config_default(&cfg);
    (void)pal_prob_thresh_from_ppm(UINT32_C(500000), &q32);
    cfg.mutation_rate_q32 = q32;
    cfg.allow_indel = 0U;
    cfg.tick = 1U;
    pal_prng_seed(&rng, UINT64_C(20261215));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && g_out.length == 8U && res.insertion_count == 0U && res.deletion_count == 0U, "fix2_sub_only");
    fill_snapshot(1U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F2 (Fixture 3): operand tweak only (mode=1 on variable-operand genome, including wrap) */
    {
        pal_instruction_t wrap_insns[2] = {
            { (uint8_t)PAL_OP_MOVE, 0 },
            { (uint8_t)PAL_OP_MOVE, 4 }
        };
        (void)pal_genome_init(&g_in, wrap_insns, 2U, 1U, 64U);
        pal_prng_seed(&rng, UINT64_C(77));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_self(&g_in, (uint8_t)PAL_SELF_MUTATE_OPERAND_TWEAK, 0U, 5U, 1U, 64U, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK && g_out.length == 2U && res.events_emitted == 1U, "fix3_op_tweak");
        fill_snapshot(2U, &g_out, &res, &ev_buf, pre_rng, rng);
    }

    /* F3 (Fixture 4): insertion only (seed=32, rate=0.15) */
    pal_mutate_config_default(&cfg);
    (void)pal_prob_thresh_from_ppm(UINT32_C(150000), &q32);
    cfg.mutation_rate_q32 = q32;
    cfg.tick = 1U;
    pal_prng_seed(&rng, UINT64_C(32));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.events_emitted == 1U && res.insertion_count == 1U && g_out.length == 9U, "fix4_insert_only");
    fill_snapshot(3U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F4 (Fixture 5): deletion only (seed=47, rate=0.15) */
    pal_prng_seed(&rng, UINT64_C(47));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.events_emitted == 1U && res.deletion_count == 1U && g_out.length == 7U, "fix5_delete_only");
    fill_snapshot(4U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F5 (Fixture 6): multiple mutation types in one genome (seed=20, rate=0.35 -> sub+ins+del) */
    (void)pal_prob_thresh_from_ppm(UINT32_C(350000), &q32);
    cfg.mutation_rate_q32 = q32;
    cfg.tick = 2U;
    pal_prng_seed(&rng, UINT64_C(20));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.substitution_count >= 1U && res.insertion_count == 1U && res.deletion_count == 1U, "fix6_multi");
    fill_snapshot(5U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F6 (Fixture 7): fixed-operand substitution fallback ([NOOP(0), NOOP(0)], mode=1) */
    {
        pal_instruction_t noop_insns[2] = {
            { (uint8_t)PAL_OP_NOOP, 0 },
            { (uint8_t)PAL_OP_NOOP, 0 }
        };
        (void)pal_genome_init(&g_in, noop_insns, 2U, 1U, 64U);
        pal_prng_seed(&rng, UINT64_C(91));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_self(&g_in, (uint8_t)PAL_SELF_MUTATE_OPERAND_TWEAK, 0U, 6U, 1U, 64U, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK && res.events_emitted == 1U && ev_arr[0].op_type == (uint8_t)PAL_MUT_OP_SUBSTITUTE, "fix7_fixed_op_fallback");
        fill_snapshot(6U, &g_out, &res, &ev_buf, pre_rng, rng);
    }

    /* F7 (Fixture 8): replacement == original exercising retry behavior (seed=181, mode=2, pc=1 on g_forager) */
    pal_prng_seed(&rng, UINT64_C(181));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_self(&g_forager, (uint8_t)PAL_SELF_MUTATE_NEXT_SLOT, 1U, 7U, 1U, 64U, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.substitution_retries == 1U && res.genome_changed == 1U, "fix8_retry_diff");
    fill_snapshot(7U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F8 (Fixture 9a): genome at min_length=1 where insert misses -> delete blocked (0 delete RNG draws) */
    {
        pal_instruction_t min1[1] = { { (uint8_t)PAL_OP_SENSE, 0 } };
        (void)pal_genome_init(&g_in, min1, 1U, 1U, 64U);
        pal_mutate_config_default(&cfg);
        (void)pal_prob_thresh_from_ppm(UINT32_C(200000), &q32);
        cfg.mutation_rate_q32 = q32;
        cfg.tick = 9U;
        pal_prng_seed(&rng, UINT64_C(3));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_genome(&g_in, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK && g_out.length == 1U && res.delete_blocked_min_len == 1U, "fix9a_min_len_blocked");
        fill_snapshot(8U, &g_out, &res, &ev_buf, pre_rng, rng);

        /* F9 (Fixture 9b): genome at min_length=1 with rate=100% -> insert grows to 2, then delete runs */
        cfg.mutation_rate_q32 = PAL_Q32_ONE;
        pal_prng_seed(&rng, UINT64_C(11));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_genome(&g_in, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK && res.insertion_count == 1U && res.deletion_count == 1U && g_out.length == 1U, "fix9b_min_len_ins_then_del");
        fill_snapshot(9U, &g_out, &res, &ev_buf, pre_rng, rng);
    }

    /* F10 (Fixture 10): genome at max_length=64 -> insert blocked (0 draws), sub + del work */
    init_64_forager(&g_in);
    pal_mutate_config_default(&cfg);
    (void)pal_prob_thresh_from_ppm(UINT32_C(250000), &q32);
    cfg.mutation_rate_q32 = q32;
    cfg.tick = 10U;
    pal_prng_seed(&rng, UINT64_C(55));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_in, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.insert_blocked_max_len == 1U && g_out.length <= PAL_MAX_GENOME_LEN, "fix10_max_len_blocked");
    fill_snapshot(10U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F11 (Fixture 11): mutation decisions all fail (nonzero rate 0.05, seed=3 -> 0 events, 10 Bernoulli draws) */
    pal_mutate_config_default(&cfg);
    (void)pal_prob_thresh_from_ppm(UINT32_C(50000), &q32);
    cfg.mutation_rate_q32 = q32;
    cfg.tick = 3U;
    pal_prng_seed(&rng, UINT64_C(3));
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.events_emitted == 0U && res.genome_changed == 0U && pal_genome_equal(&g_forager, &g_out), "fix11_all_decisions_miss");
    fill_snapshot(11U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F12 (Fixture 12): retry lands on same NOOP(0) twice -> 1 event emitted, genome_changed == 0 */
    {
        pal_instruction_t noop1[1] = { { (uint8_t)PAL_OP_NOOP, 0 } };
        (void)pal_genome_init(&g_in, noop1, 1U, 1U, 64U);
        pal_prng_seed(&rng, UINT64_C(176));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_self(&g_in, (uint8_t)PAL_SELF_MUTATE_RANDOM_SUB, 0U, 12U, 1U, 64U, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK && res.events_emitted == 1U && res.substitution_retries == 1U && res.genome_changed == 0U && res.events_changed_instruction == 0U, "fix12_same_twice_noop");
        fill_snapshot(12U, &g_out, &res, &ev_buf, pre_rng, rng);
    }

    /* F13 (Fixture 15): event-buffer capacity exhaustion (cap=2 vs 6 emitted events on seed=20, rate=0.35) */
    {
        pal_mutation_event_t small_arr[2];
        pal_mutation_event_buf_t small_buf;
        cb_trace_t cb_tr = { 0U, 0U };
        pal_mutate_config_default(&cfg);
        (void)pal_prob_thresh_from_ppm(UINT32_C(350000), &q32);
        cfg.mutation_rate_q32 = q32;
        cfg.tick = 2U;
        pal_prng_seed(&rng, UINT64_C(20));
        pre_rng = rng;
        pal_mutation_event_buf_init(&small_buf, small_arr, 2U);
        st = pal_mutate_genome(&g_forager, &cfg, &rng, &g_out, &res, &small_buf, test_cb, &cb_tr);
        CHECK(
            st == PAL_OK &&
            small_buf.count == 2U &&
            small_buf.overflowed == 1U &&
            small_buf.dropped_count == 4U &&
            res.events_emitted == 6U &&
            cb_tr.cb_calls == 6U &&
            cb_tr.last_seq == 5U &&
            small_arr[0].index == g_pal_mut_report.fixtures[5].events[0].index &&
            small_arr[1].index == g_pal_mut_report.fixtures[5].events[1].index &&
            pal_isa_instructions_equal(small_arr[0].new_inst, g_pal_mut_report.fixtures[5].events[0].new_inst) &&
            pal_isa_instructions_equal(small_arr[1].new_inst, g_pal_mut_report.fixtures[5].events[1].new_inst),
            "fix15_event_buf_exhaustion_preserves_first2"
        );
        fill_snapshot(13U, &g_out, &res, &small_buf, pre_rng, rng);
    }

    /* F14 (Fixture 16a): alternate seed=1001 after 5 pre-draws + self_mutate mode=0 */
    pal_prng_seed(&rng, UINT64_C(1001));
    (void)pal_prng_next_u32(&rng);
    (void)pal_prng_next_u32(&rng);
    (void)pal_prng_next_u32(&rng);
    (void)pal_prng_next_u32(&rng);
    (void)pal_prng_next_u32(&rng);
    pre_rng = rng;
    pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
    st = pal_mutate_self(&g_forager, (uint8_t)PAL_SELF_MUTATE_RANDOM_SUB, 0U, 14U, 1U, 64U, &rng, &g_out, &res, &ev_buf, NULL, NULL);
    CHECK(st == PAL_OK && res.events_emitted == 1U, "fix16a_midstream_self_sub");
    fill_snapshot(14U, &g_out, &res, &ev_buf, pre_rng, rng);

    /* F15 (Fixture 16b): exploratory mutator genome (9 instructions) with seed=20261215, rate=0.06 */
    {
        pal_instruction_t exp_insns[9] = {
            { (uint8_t)PAL_OP_SENSE,      2 },
            { (uint8_t)PAL_OP_MOVE,       4 },
            { (uint8_t)PAL_OP_GATHER,     0 },
            { (uint8_t)PAL_OP_METABOLIZE, 0 },
            { (uint8_t)PAL_OP_SKIP_IF,    3 },
            { (uint8_t)PAL_OP_HALT,       0 },
            { (uint8_t)PAL_OP_REPRODUCE,  0 },
            { (uint8_t)PAL_OP_MUTATE,     1 },
            { (uint8_t)PAL_OP_HALT,       0 }
        };
        (void)pal_genome_init(&g_in, exp_insns, 9U, 1U, 64U);
        pal_mutate_config_default(&cfg);
        (void)pal_prob_thresh_from_ppm(UINT32_C(60000), &q32);
        cfg.mutation_rate_q32 = q32;
        cfg.tick = 15U;
        pal_prng_seed(&rng, UINT64_C(20261215));
        pre_rng = rng;
        pal_mutation_event_buf_init(&ev_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_genome(&g_in, &cfg, &rng, &g_out, &res, &ev_buf, NULL, NULL);
        CHECK(st == PAL_OK, "fix16b_exploratory_6pct");
        fill_snapshot(15U, &g_out, &res, &ev_buf, pre_rng, rng);
    }

    /* Fixtures 13 & 14: Invalid genome, invalid config, invalid mode, aliasing & null safety */
    {
        pal_genome_t bad_g = g_forager;
        pal_genome_t orig_out = g_forager;
        pal_mutation_event_buf_t guard_buf;

        bad_g.code[0].opcode = 250U;
        pal_prng_seed(&rng, UINT64_C(1234));
        saved_rng = rng;
        pal_mutate_config_default(&cfg);
        pal_mutation_event_buf_init(&guard_buf, ev_arr, (uint16_t)PAL_MAX_MUTATION_EVENTS);
        st = pal_mutate_genome(&bad_g, &cfg, &rng, &orig_out, NULL, &guard_buf, NULL, NULL);
        g_pal_mut_report.invalid_genome_status = (uint32_t)st;
        CHECK(
            st == PAL_ERR_INVALID_OPCODE &&
            rng.state == saved_rng.state &&
            rng.inc == saved_rng.inc &&
            pal_genome_equal(&orig_out, &g_forager) &&
            guard_buf.count == 0U &&
            guard_buf.overflowed == 0U,
            "fix13_invalid_genome_preserves_state"
        );

        /* Invalid config: mutation_rate_q32 > PAL_Q32_ONE */
        cfg.mutation_rate_q32 = PAL_Q32_ONE + UINT64_C(1);
        st = pal_mutate_genome(&g_forager, &cfg, &rng, &orig_out, NULL, &guard_buf, NULL, NULL);
        g_pal_mut_report.invalid_cfg_status = (uint32_t)st;
        CHECK(
            st == PAL_ERR_INVALID_ARG &&
            rng.state == saved_rng.state &&
            pal_genome_equal(&orig_out, &g_forager) &&
            guard_buf.count == 0U,
            "fix14_invalid_cfg_preserves_state"
        );

        /* Invalid self-mutation mode == 3 + aliasing in_genome == out_genome preserved on failure */
        g_in = g_forager;
        st = pal_mutate_self(&g_in, 3U, 0U, 0U, 1U, 64U, &rng, &g_in, NULL, &guard_buf, NULL, NULL);
        g_pal_mut_report.invalid_mode_status = (uint32_t)st;
        CHECK(
            st == PAL_ERR_INVALID_ARG &&
            rng.state == saved_rng.state &&
            pal_genome_equal(&g_in, &g_forager) &&
            guard_buf.count == 0U,
            "fix14_invalid_mode_alias_preserved"
        );

        /* Counter helper test */
        {
            pal_organism_t org;
            CHECK(pal_organism_init_founder(&org, 1, 0U, 20, 60, 40U, 0U, 0U) == PAL_OK, "org_for_counter");
            CHECK(pal_mutate_apply_counters(&org, 3U, true) == PAL_OK, "apply_inherited_counters");
            CHECK(org.mutation_count == 3U && org.inherited_mutation_count == 3U, "counters_inherited_3");
            CHECK(pal_mutate_apply_counters(&org, 1U, false) == PAL_OK, "apply_self_counter");
            CHECK(org.mutation_count == 4U && org.inherited_mutation_count == 3U, "counters_self_total_4");
        }
    }

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_mut_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_mut_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_mut_report.tests_failed == 0U) ? 0 : 1;
}
