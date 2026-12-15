#include "palimpsest/pal_limits.h"
#include "palimpsest/pal_types.h"
#include "palimpsest/pal_prng.h"
#include "palimpsest/pal_isa.h"
#include "palimpsest/pal_genome.h"
#include "palimpsest/pal_memory.h"
#include "emu_uart.h"

#define PAL_TEST_REPORT_MAGIC UINT32_C(0x50414C31) /* "PAL1" */

typedef struct {
    uint32_t magic;
    uint32_t tests_run;
    uint32_t tests_passed;
    uint32_t tests_failed;
    uint32_t first_fail_line;
    uint32_t struct_sizes[8];
    uint32_t pcg32_seed42[32];
    uint32_t pcg32_seed20261215[32];
    uint32_t pcg32_seed0[32];
    uint32_t pcg32_seed_u64max[32];
    uint32_t pcg32_below10[8];
    int32_t  pcg32_range_m4_4[8];
    uint32_t pcg32_reject_3e9[16];
    uint32_t bern_60k_hits_1000;
    uint32_t bern_1m_hits_32;
    uint32_t _pad_q;
    uint64_t thresh_60000ppm;
    uint64_t reject_final_state;
    uint64_t reject_final_inc;
} pal_test_report_t;

volatile pal_test_report_t g_pal_test_report;

static void record_check(bool cond, uint32_t line, const char *name) {
    g_pal_test_report.tests_run += 1U;
    if (cond) {
        g_pal_test_report.tests_passed += 1U;
        emu_uart_puts("PASS ");
    } else {
        g_pal_test_report.tests_failed += 1U;
        if (g_pal_test_report.first_fail_line == 0U) {
            g_pal_test_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
    }
    emu_uart_puts(name);
    emu_uart_puts("\n");
}

#define CHECK(cond, name) record_check((cond), (uint32_t)__LINE__, (name))

static void test_fixed_width_and_overflow(void) {
    uint32_t u32_out = 0U;
    uint64_t u64_out = 0U;

    CHECK(sizeof(pal_instruction_t) == 2U, "sizeof(pal_instruction_t)==2");
    CHECK(sizeof(pal_genome_t) == 130U, "sizeof(pal_genome_t)==130");
    CHECK(sizeof(pal_prng_t) == 16U, "sizeof(pal_prng_t)==16");
    CHECK(sizeof(pal_mem_snapshot_t) == 32U, "sizeof(pal_mem_snapshot_t)==32");
    CHECK(sizeof(pal_mem_accountant_t) == 32U, "sizeof(pal_mem_accountant_t)==32");

    CHECK(pal_u32_add_checked(100U, 200U, &u32_out) && u32_out == 300U, "u32_add_ok");
    CHECK(!pal_u32_add_checked(UINT32_MAX, 1U, &u32_out), "u32_add_overflow");
    CHECK(!pal_u32_mul_checked(UINT32_C(70000), UINT32_C(70000), &u32_out), "u32_mul_overflow");
    CHECK(pal_u32_mul_checked(1024U, 2048U, &u32_out) && u32_out == UINT32_C(2097152), "u32_mul_ok");
    CHECK(!pal_u64_add_checked(UINT64_MAX, UINT64_C(1), &u64_out), "u64_add_overflow");
    CHECK(PAL_INVALID_ORGANISM_ID == INT32_C(0), "sentinel_id_zero");
}

static void test_prng_pcg32(void) {
    pal_prng_t rng_a;
    pal_prng_t rng_b;
    pal_prng_t rng_shadow;
    uint64_t t0 = 0U;
    uint64_t t60k = 0U;
    uint64_t t1m = 0U;
    uint32_t i;
    uint32_t hits = 0U;
    uint32_t hits_1m = 0U;
    int32_t dummy_i32 = 0;
    uint32_t dummy_u32 = 0U;
    bool dummy_b = false;

    pal_prng_seed(&rng_a, UINT64_C(42));
    pal_prng_seed(&rng_b, UINT64_C(42));
    for (i = 0U; i < 32U; ++i) {
        uint32_t va = pal_prng_next_u32(&rng_a);
        uint32_t vb = pal_prng_next_u32(&rng_b);
        g_pal_test_report.pcg32_seed42[i] = va;
        CHECK(va == vb, "pcg32_seed42_reproducible");
    }

    pal_prng_seed(&rng_a, UINT64_C(20261215));
    for (i = 0U; i < 32U; ++i) {
        g_pal_test_report.pcg32_seed20261215[i] = pal_prng_next_u32(&rng_a);
    }

    pal_prng_seed(&rng_a, UINT64_C(0));
    pal_prng_seed(&rng_b, UINT64_MAX);
    for (i = 0U; i < 32U; ++i) {
        g_pal_test_report.pcg32_seed0[i] = pal_prng_next_u32(&rng_a);
        g_pal_test_report.pcg32_seed_u64max[i] = pal_prng_next_u32(&rng_b);
    }
    CHECK(g_pal_test_report.pcg32_seed0[0] != g_pal_test_report.pcg32_seed_u64max[0], "distinct_seeds_diverge");

    /* Bounded draws, range_i32, zero-draw bound==1, Q0.32 thresholds */
    pal_prng_seed(&rng_a, UINT64_C(1001));
    for (i = 0U; i < 8U; ++i) {
        uint32_t d = pal_prng_below(&rng_a, 10U);
        g_pal_test_report.pcg32_below10[i] = d;
        CHECK(d < 10U, "pcg32_below10_in_bounds");
    }
    for (i = 0U; i < 8U; ++i) {
        int32_t rv = 0;
        pal_status_t st = pal_prng_range_i32(&rng_a, -4, 4, &rv);
        g_pal_test_report.pcg32_range_m4_4[i] = rv;
        CHECK(st == PAL_OK && rv >= -4 && rv <= 4, "pcg32_range_m4_4_in_bounds");
    }

    CHECK(pal_prob_thresh_from_ppm(0U, &t0) == PAL_OK && t0 == UINT64_C(0), "prob_0ppm");
    CHECK(pal_prob_thresh_from_ppm(60000U, &t60k) == PAL_OK, "prob_60000ppm");
    g_pal_test_report.thresh_60000ppm = t60k;
    CHECK(pal_prob_thresh_from_ppm(1000000U, &t1m) == PAL_OK && t1m == PAL_Q32_ONE, "prob_1m_ppm");
    CHECK(pal_prob_thresh_from_ppm(1000001U, &t0) == PAL_ERR_INVALID_ARG, "prob_over_1m_rejected");

    /* State preservation on ALL invalid inputs and zero-draw primitives */
    {
        uint64_t saved_state = rng_a.state;
        uint64_t saved_inc = rng_a.inc;
        CHECK(pal_prng_below_checked(&rng_a, 0U, &dummy_u32) == PAL_ERR_INVALID_ARG, "below0_invalid");
        CHECK(rng_a.state == saved_state && rng_a.inc == saved_inc, "below0_preserves_state");
        CHECK(pal_prng_range_i32(&rng_a, 5, 4, &dummy_i32) == PAL_ERR_INVALID_ARG, "range_inverted_rejected");
        CHECK(rng_a.state == saved_state && rng_a.inc == saved_inc, "range_inverted_preserves_state");
        CHECK(pal_prng_bernoulli_q32_checked(&rng_a, PAL_Q32_ONE + UINT64_C(1), &dummy_b) == PAL_ERR_INVALID_ARG, "bern_over_q32_invalid");
        CHECK(rng_a.state == saved_state && rng_a.inc == saved_inc, "bern_over_q32_preserves_state");
        CHECK(!pal_prng_bernoulli_q32(&rng_a, UINT64_C(0)), "bern_zero_false");
        CHECK(rng_a.state == saved_state && rng_a.inc == saved_inc, "bern_zero_preserves_state");
        CHECK(pal_prng_below(&rng_a, 1U) == 0U && rng_a.state == saved_state, "below1_zero_draws");
    }

    /* Probability 100% consumes 1 draw per trial & always returns true */
    {
        pal_prng_t r_full;
        pal_prng_t r_raw;
        pal_prng_seed(&r_full, UINT64_C(77));
        pal_prng_seed(&r_raw, UINT64_C(77));
        for (i = 0U; i < 32U; ++i) {
            if (pal_prng_bernoulli_q32(&r_full, t1m)) {
                hits_1m += 1U;
            }
            (void)pal_prng_next_u32(&r_raw);
        }
        g_pal_test_report.bern_1m_hits_32 = hits_1m;
        CHECK(hits_1m == 32U && r_full.state == r_raw.state, "bern_100pct_all_true_and_advances");
    }

    /* Rejection sampling stress test: bound = 3,000,000,000 rejects ~30.15% of raw words */
    {
        uint32_t bound = UINT32_C(3000000000);
        uint32_t thresh = (uint32_t)(0U - bound) % bound;
        pal_prng_seed(&rng_a, UINT64_C(123456));
        pal_prng_seed(&rng_shadow, UINT64_C(123456));
        for (i = 0U; i < 16U; ++i) {
            uint32_t val = pal_prng_below(&rng_a, bound);
            uint32_t r_raw;
            do {
                r_raw = pal_prng_next_u32(&rng_shadow);
            } while (r_raw < thresh);
            g_pal_test_report.pcg32_reject_3e9[i] = val;
            CHECK(val == (r_raw % bound) && rng_a.state == rng_shadow.state, "rejection_sampling_state_exact");
        }
        g_pal_test_report.reject_final_state = rng_a.state;
        g_pal_test_report.reject_final_inc = rng_a.inc;
    }

    for (i = 0U; i < 1000U; ++i) {
        if (pal_prng_bernoulli_q32(&rng_a, t60k)) {
            hits += 1U;
        }
    }
    g_pal_test_report.bern_60k_hits_1000 = hits;
    CHECK(hits > 30U && hits < 100U, "bern_60k_plausible_rate");
}

static void test_isa_validation(void) {
    uint8_t op;
    pal_instruction_t valid = { (uint8_t)PAL_OP_MOVE, 4 };
    pal_instruction_t bad_op = { 10U, 0 };
    pal_instruction_t bad_hi = { (uint8_t)PAL_OP_MOVE, 5 };
    pal_instruction_t bad_lo = { (uint8_t)PAL_OP_SENSE, -1 };

    for (op = 0U; op < (uint8_t)PAL_NUM_OPCODES; ++op) {
        const pal_insn_spec_t *spec = pal_isa_get_spec(op);
        CHECK(spec != NULL && spec->opcode == op, "isa_spec_exists");
    }
    CHECK(pal_isa_get_spec(10U) == NULL, "isa_unknown_op_null");
    CHECK(pal_isa_validate_instruction(valid) == PAL_OK, "isa_valid_move4");
    CHECK(pal_isa_validate_instruction(bad_op) == PAL_ERR_INVALID_OPCODE, "isa_bad_opcode");
    CHECK(pal_isa_validate_instruction(bad_hi) == PAL_ERR_INVALID_OPERAND, "isa_bad_op_high");
    CHECK(pal_isa_validate_instruction(bad_lo) == PAL_ERR_INVALID_OPERAND, "isa_bad_op_low");
    CHECK(pal_isa_get_spec(PAL_OP_REPRODUCE)->virtual_cost == 5U, "isa_reproduce_ref_vcost");
}

static void test_genome_storage(void) {
    pal_genome_t g1;
    pal_genome_t g2;
    pal_instruction_t ins = { (uint8_t)PAL_OP_NOOP, 0 };
    pal_instruction_t bad = { (uint8_t)PAL_OP_NOOP, 1 };
    pal_instruction_t many[PAL_MAX_GENOME_LEN + 1U];
    size_t i;

    for (i = 0U; i <= PAL_MAX_GENOME_LEN; ++i) {
        many[i] = ins;
    }

    CHECK(pal_genome_init_default_forager(&g1) == PAL_OK && g1.length == 8U, "genome_default_forager");
    CHECK(pal_genome_get(&g1, 0U, &ins) == PAL_OK && ins.opcode == PAL_OP_SENSE && ins.operand == 2, "genome_get_0");
    CHECK(pal_genome_get(&g1, 8U, &ins) == PAL_ERR_OUT_OF_BOUNDS, "genome_get_oob");
    CHECK(pal_genome_copy(&g2, &g1) == PAL_OK && pal_genome_equal(&g1, &g2), "genome_copy_and_equal");

    CHECK(pal_genome_init(&g2, many, 0U, 1U, PAL_MAX_GENOME_LEN) == PAL_ERR_GENOME_LENGTH, "genome_len_0_rejected");
    CHECK(pal_genome_init(&g2, many, PAL_MAX_GENOME_LEN + 1U, 1U, PAL_MAX_GENOME_LEN) == PAL_ERR_GENOME_LENGTH, "genome_len_65_rejected");
    CHECK(pal_genome_init(&g2, &bad, 1U, 1U, PAL_MAX_GENOME_LEN) == PAL_ERR_INVALID_OPERAND, "genome_bad_inst_rejected");
}

static void test_memory_arenas_and_accountant(void) {
    uint8_t backing[4U * 16U];
    uint8_t flags[4];
    pal_slot_arena_t slots;
    uint32_t s0 = PAL_INVALID_INDEX;
    uint32_t s1 = PAL_INVALID_INDEX;
    uint32_t s2 = PAL_INVALID_INDEX;
    uint32_t s3 = PAL_INVALID_INDEX;
    uint32_t sx = PAL_INVALID_INDEX;
    void *p = NULL;

    uint8_t bump_buf[32];
    pal_bump_arena_t bump;
    void *bp0 = NULL;
    void *bp1 = NULL;

    pal_mem_budget_config_t cfg;
    pal_mem_accountant_t acct;
    pal_mem_snapshot_t snap;
    bool allowed = false;

    /* Slot arena allocation, failure safety, free, deterministic reuse */
    CHECK(pal_slot_arena_init(&slots, backing, flags, 4U, 16U) == PAL_OK, "slot_arena_init");
    CHECK(pal_slot_arena_alloc(&slots, &s0, &p) == PAL_OK && s0 == 0U, "slot_alloc_0");
    ((uint8_t *)p)[0] = 0xAAU;
    CHECK(pal_slot_arena_alloc(&slots, &s1, &p) == PAL_OK && s1 == 1U, "slot_alloc_1");
    CHECK(pal_slot_arena_alloc(&slots, &s2, &p) == PAL_OK && s2 == 2U, "slot_alloc_2");
    CHECK(pal_slot_arena_alloc(&slots, &s3, &p) == PAL_OK && s3 == 3U, "slot_alloc_3");
    CHECK(slots.used_count == 4U && slots.peak_count == 4U, "slot_counts_full");

    CHECK(pal_slot_arena_alloc(&slots, &sx, &p) == PAL_ERR_CAPACITY, "slot_alloc_full_rejected");
    CHECK(slots.alloc_failures == 1U && backing[0] == 0xAAU, "slot_full_no_corruption");

    CHECK(pal_slot_arena_free(&slots, 1U) == PAL_OK && slots.used_count == 3U, "slot_free_1");
    CHECK(pal_slot_arena_free(&slots, 1U) == PAL_ERR_INVALID_ARG, "slot_double_free_rejected");
    CHECK(pal_slot_arena_free(&slots, 4U) == PAL_ERR_OUT_OF_BOUNDS, "slot_oob_free_rejected");
    CHECK(pal_slot_arena_alloc(&slots, &sx, &p) == PAL_OK && sx == 1U, "slot_reuse_lowest_1");

    /* Bump arena alignment & bounded failure */
    CHECK(pal_bump_arena_init(&bump, bump_buf, sizeof(bump_buf)) == PAL_OK, "bump_init");
    CHECK(pal_bump_arena_alloc(&bump, 5U, 4U, &bp0) == PAL_OK, "bump_alloc_5_align4");
    CHECK(pal_bump_arena_alloc(&bump, 8U, 8U, &bp1) == PAL_OK && (((uintptr_t)bp1) & 7U) == 0U, "bump_alloc_8_align8");
    CHECK(pal_bump_arena_alloc(&bump, 32U, 4U, &bp1) == PAL_ERR_CAPACITY && bump.alloc_failures == 1U, "bump_overflow_rejected");
    pal_bump_arena_reset(&bump);
    CHECK(bump.offset_bytes == 0U && bump.peak_bytes == 16U, "bump_reset_preserves_peak");

    /* Modeled memory accountant matching Python test_substrate.py exact numbers */
    CHECK(pal_mem_budget_config_default(&cfg, true, PAL_DEVICE_SRAM_REF_BYTES + 1U) == PAL_ERR_MEMORY_BUDGET, "budget_over_sram_rejected");
    CHECK(pal_mem_budget_config_default(&cfg, true, 900U) == PAL_OK, "budget_900_ok");
    CHECK(pal_mem_accountant_init(&acct, &cfg) == PAL_OK, "acct_init_ok");
    CHECK(pal_mem_accountant_snapshot(&acct, 2U, 18U, 3U, &snap) == PAL_OK && snap.total_used_bytes == 784U, "acct_snap_784");
    CHECK(pal_mem_accountant_can_allocate_child(&acct, 2U, 18U, 3U, 5U, &allowed) == PAL_OK && allowed, "acct_child5_fits_892");
    CHECK(pal_mem_accountant_can_allocate_child(&acct, 2U, 18U, 3U, 8U, &allowed) == PAL_OK && !allowed, "acct_child8_rejected_904");
    CHECK(pal_mem_accountant_can_grow_genome(&acct, 2U, 18U, 3U, 29U, &allowed) == PAL_OK && allowed, "acct_grow29_fits_900");
    CHECK(pal_mem_accountant_can_grow_genome(&acct, 2U, 18U, 3U, 30U, &allowed) == PAL_OK && !allowed, "acct_grow30_rejected");
    pal_mem_accountant_record_failure(&acct);
    CHECK(acct.allocation_failures == 1U, "acct_failure_counter");
}

int main(void) {
    g_pal_test_report.magic = PAL_TEST_REPORT_MAGIC;
    g_pal_test_report.tests_run = 0U;
    g_pal_test_report.tests_passed = 0U;
    g_pal_test_report.tests_failed = 0U;
    g_pal_test_report.first_fail_line = 0U;

    g_pal_test_report.struct_sizes[0] = (uint32_t)sizeof(pal_instruction_t);
    g_pal_test_report.struct_sizes[1] = (uint32_t)sizeof(pal_genome_t);
    g_pal_test_report.struct_sizes[2] = (uint32_t)sizeof(pal_prng_t);
    g_pal_test_report.struct_sizes[3] = (uint32_t)sizeof(pal_slot_arena_t);
    g_pal_test_report.struct_sizes[4] = (uint32_t)sizeof(pal_bump_arena_t);
    g_pal_test_report.struct_sizes[5] = (uint32_t)sizeof(pal_mem_accountant_t);
    g_pal_test_report.struct_sizes[6] = (uint32_t)sizeof(pal_mem_snapshot_t);
    g_pal_test_report.struct_sizes[7] = (uint32_t)sizeof(pal_insn_spec_t);

    emu_uart_puts("PALIMPSEST M2.0.1 C99 Foundation Tests\n");
    test_fixed_width_and_overflow();
    test_prng_pcg32();
    test_isa_validation();
    test_genome_storage();
    test_memory_arenas_and_accountant();

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_test_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_test_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_test_report.tests_failed == 0U) ? 0 : 1;
}
