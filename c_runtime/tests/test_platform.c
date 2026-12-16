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
#include "palimpsest/pal_interp.h"
#include "palimpsest/pal_metrics.h"
#include "palimpsest/pal_simulation.h"
#include "palimpsest/pal_hal.h"
#include "palimpsest/pal_entropy.h"
#include "palimpsest/pal_checkpoint.h"
#include "palimpsest/pal_observer.h"
#include "emu_uart.h"

#define PAL_PLAT_REPORT_MAGIC UINT32_C(0x504C5446) /* "PLTF" */
#define TEST_NV_BYTES         (2U * PAL_CKPT_MIN_SLOT_BYTES) /* 256 KiB simulated ReRAM */

typedef struct {
    uint32_t magic;
    uint32_t tests_run;
    uint32_t tests_passed;
    uint32_t tests_failed;
    uint32_t first_fail_line;
    uint32_t ckpt_payload_bytes;
    uint32_t ckpt_pages_written;
    uint64_t uninterrupted_rng_state;
    uint64_t resumed_rng_state;
} pal_plat_report_t;

volatile pal_plat_report_t g_pal_plat_report;

static uint8_t g_nv_backing[TEST_NV_BYTES];
static uint8_t g_diag_backing[512];
static pal_sim_t g_sim_ref;
static pal_sim_t g_sim_work;
static pal_sim_t g_sim_rec;
static pal_tick_metrics_t g_tm_ref;
static pal_tick_metrics_t g_tm_res;

static void check(bool cond, const char *name, uint32_t line) {
    g_pal_plat_report.tests_run++;
    if (cond) {
        g_pal_plat_report.tests_passed++;
        emu_uart_puts("PASS ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    } else {
        g_pal_plat_report.tests_failed++;
        if (g_pal_plat_report.first_fail_line == 0U) {
            g_pal_plat_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    }
}

#define CHECK(cond, name) check((cond), (name), (uint32_t)__LINE__)

static void build_test_cfg(pal_sim_config_t *cfg, uint64_t seed) {
    pal_sim_config_default(cfg);
    cfg->seed = seed;
    cfg->ticks = 25U;
    cfg->initial_population = 8U;
    cfg->initial_energy = 26;
    cfg->max_energy = 64;
    cfg->max_lifespan = 40U;
    cfg->env.width = 6U;
    cfg->env.height = 6U;
    cfg->env.initial_cell_resources = 14;
    cfg->env.initial_resource_jitter = 4;
    cfg->env.max_cell_resources = 24;
    cfg->env.replenish_rate = 2;
    cfg->env.cell_capacity = 3U;
    cfg->env.max_population = 32U;
    cfg->reproduction.reproduction_energy_threshold = 28;
    cfg->reproduction.reproduction_energy_cost = 14;
    cfg->reproduction.offspring_initial_energy = 14;
    cfg->reproduction.min_reproduction_age = 2U;
    (void)pal_prob_thresh_from_ppm(80000U, &cfg->reproduction.mutation_rate_q32);
    (void)pal_mem_budget_config_default(&cfg->memory_budget, true, 8192U);
}

static bool sims_bit_equal(const pal_sim_t *a, const pal_sim_t *b) {
    uint32_t i;
    if (a->rng.state != b->rng.state || a->rng.inc != b->rng.inc) {
        return false;
    }
    if (a->current_tick != b->current_tick || a->ticks_executed != b->ticks_executed ||
        a->living_count != b->living_count || a->lineage.count != b->lineage.count ||
        a->total_births != b->total_births || a->total_deaths != b->total_deaths ||
        a->next_organism_id != b->next_organism_id || a->cumulative_virtual_cost != b->cumulative_virtual_cost ||
        a->final_memory_used_bytes != b->final_memory_used_bytes ||
        a->peak_memory_used_bytes != b->peak_memory_used_bytes) {
        return false;
    }
    for (i = 0U; i < a->living_count; ++i) {
        uint16_t sa = a->living_slots[i];
        uint16_t sb = b->living_slots[i];
        if (sa != sb) {
            return false;
        }
        if (a->organisms[sa].organism_id != b->organisms[sb].organism_id ||
            a->organisms[sa].energy != b->organisms[sb].energy ||
            a->organisms[sa].pc != b->organisms[sb].pc ||
            a->organisms[sa].mutation_count != b->organisms[sb].mutation_count) {
            return false;
        }
        if (!pal_genome_equal(&a->genomes[a->organisms[sa].genome_slot],
                              &b->genomes[b->organisms[sb].genome_slot])) {
            return false;
        }
    }
    return true;
}

static void test_hal_and_entropy(void) {
    pal_hal_t hal;
    pal_hal_t empty_hal;
    pal_hal_test_ctx_t hctx;
    pal_hal_mem_info_t minfo;
    pal_entropy_seed_report_t erep;
    pal_prng_t r1, r2;
    uint64_t ms = 0U;
    uint32_t words[2] = { 0U, 0U };

    /* Null HAL vtable must explicitly return PAL_ERR_UNSUPPORTED (no silent fallback) */
    empty_hal.platform_name = "empty";
    empty_hal.capabilities_mask = 0U;
    empty_hal.init_fn = NULL;
    empty_hal.deinit_fn = NULL;
    empty_hal.millis_fn = NULL;
    empty_hal.wdt_feed_fn = NULL;
    empty_hal.entropy_words_fn = NULL;
    empty_hal.nv_read_fn = NULL;
    empty_hal.nv_write_page_fn = NULL;
    empty_hal.mem_info_fn = NULL;
    empty_hal.diag_write_fn = NULL;
    empty_hal.ctx = NULL;

    CHECK(pal_hal_init(&empty_hal) == PAL_ERR_UNSUPPORTED, "hal_empty_init_unsupported");
    CHECK(pal_hal_millis(&empty_hal, &ms) == PAL_ERR_UNSUPPORTED, "hal_empty_time_unsupported");
    CHECK(pal_hal_get_entropy(&empty_hal, words, 2U) == PAL_ERR_UNSUPPORTED, "hal_empty_entropy_unsupported");
    CHECK(pal_hal_nv_write_page(&empty_hal, 0U, g_nv_backing) == PAL_ERR_UNSUPPORTED, "hal_empty_nv_unsupported");

    CHECK(pal_hal_test_init(&hal, &hctx, g_nv_backing, TEST_NV_BYTES, g_diag_backing, sizeof(g_diag_backing)) == PAL_OK,
          "hal_test_init_ok");
    CHECK(pal_hal_init(&hal) == PAL_OK, "hal_init_ok");
    hctx.monotonic_ms = UINT64_C(12345);
    CHECK(pal_hal_millis(&hal, &ms) == PAL_OK && ms == UINT64_C(12345), "hal_millis_ok");
    CHECK(pal_hal_wdt_feed(&hal) == PAL_OK && hctx.wdt_feeds == 1U, "hal_wdt_feed_ok");
    CHECK(pal_hal_mem_info(&hal, &minfo) == PAL_OK && minfo.nv_page_size_bytes == 32U, "hal_mem_info_ok");

    /* Alignment guard on 32B ReRAM pages */
    CHECK(pal_hal_nv_write_page(&hal, 16U, g_diag_backing) == PAL_ERR_INVALID_ARG, "hal_nv_unaligned_rejected");

    /* Mode 0: Deterministic mode ignores hardware */
    hctx.entropy_available = 0U;
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_DETERMINISTIC, UINT64_C(20261215), &r1, &erep) == PAL_OK &&
          erep.resolved_seed == UINT64_C(20261215) && erep.used_hardware_entropy == 0U,
          "entropy_det_ignores_missing_hw");
    pal_prng_seed(&r2, UINT64_C(20261215));
    CHECK(r1.state == r2.state && r1.inc == r2.inc, "entropy_det_matches_prng_seed");

    /* Mode 1: Hardware-seeded fails closed on unavailable, timeout, or stuck zero */
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_HARDWARE_SEEDED, UINT64_C(99), &r1, &erep) == PAL_ERR_UNSUPPORTED,
          "entropy_hw_unavailable_fails_closed");
    hctx.entropy_available = 1U;
    hctx.force_entropy_timeout = 1U;
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_HARDWARE_SEEDED, UINT64_C(99), &r1, &erep) == PAL_ERR_TIMEOUT,
          "entropy_hw_timeout_reported");
    hctx.force_entropy_timeout = 0U;
    hctx.force_entropy_stuck_zero = 1U;
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_HARDWARE_SEEDED, UINT64_C(99), &r1, &erep) == PAL_ERR_IO,
          "entropy_hw_stuck_zero_rejected");

    /* Healthy TRNG words produce valid non-fallback seed */
    hctx.force_entropy_stuck_zero = 0U;
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_HARDWARE_SEEDED, UINT64_C(99), &r1, &erep) == PAL_OK &&
          erep.used_hardware_entropy == 1U && erep.used_authorized_fallback == 0U &&
          erep.resolved_seed != UINT64_C(0),
          "entropy_hw_healthy_ok");

    /* Mode 2: Authorized fallback sets explicit fallback flag on hw timeout */
    hctx.force_entropy_timeout = 1U;
    CHECK(pal_entropy_resolve_seed(&hal, PAL_ENTROPY_MODE_AUTHORIZED_FALLBACK, UINT64_C(777), &r1, &erep) == PAL_OK &&
          erep.used_hardware_entropy == 0U && erep.used_authorized_fallback == 1U &&
          erep.resolved_seed == UINT64_C(777) && erep.hw_status == PAL_ERR_TIMEOUT,
          "entropy_auth_fallback_flagged");
    pal_hal_deinit(&hal);
}

static void test_checkpoint_and_fault_injection(void) {
    pal_hal_t hal;
    pal_hal_test_ctx_t hctx;
    pal_checkpoint_layout_t layout;
    pal_checkpoint_slot_info_t slots[2];
    pal_checkpoint_slot_info_t loaded;
    pal_checkpoint_save_result_t sres;
    pal_sim_config_t cfg;
    pal_genome_t g0;
    int32_t best = -1;
    uint32_t t;
    uint32_t fault_calls[4];
    uint32_t f_idx;
    pal_status_t st;

    (void)pal_genome_init_default_forager(&g0);
    build_test_cfg(&cfg, UINT64_C(20261215));
    CHECK(pal_hal_test_init(&hal, &hctx, g_nv_backing, TEST_NV_BYTES, g_diag_backing, sizeof(g_diag_backing)) == PAL_OK,
          "ckpt_hal_init");
    CHECK(pal_hal_init(&hal) == PAL_OK, "ckpt_hal_enable");
    pal_checkpoint_layout_default(&layout);

    CHECK(pal_checkpoint_probe(&hal, &layout, slots, &best) == PAL_OK && best == -1, "ckpt_empty_probe_none");
    CHECK(pal_checkpoint_recover(&hal, &layout, &g_sim_rec, &loaded) == PAL_ERR_CORRUPT, "ckpt_empty_recover_corrupt");

    /* Run ref uninterrupted to tick 20, work stops at tick 10 for checkpoint 1 */
    CHECK(pal_sim_init(&g_sim_ref, &cfg, &g0, 1U) == PAL_OK, "ckpt_ref_init");
    CHECK(pal_sim_init(&g_sim_work, &cfg, &g0, 1U) == PAL_OK, "ckpt_work_init");
    for (t = 0U; t < 10U; ++t) {
        CHECK(pal_sim_step(&g_sim_work, &g_tm_res) == PAL_OK, "ckpt_step_0_9");
    }
    CHECK(pal_checkpoint_save(&hal, &layout, &g_sim_work, &sres) == PAL_OK &&
          sres.slot_used == 0U && sres.commit_seq == UINT64_C(1),
          "ckpt_save_seq1_slot0");
    g_pal_plat_report.ckpt_payload_bytes = sres.bytes_written;
    g_pal_plat_report.ckpt_pages_written = sres.pages_written;

    /* Advance work to tick 15 to test interrupted Slot 1 writes across all 4 logical stages */
    for (t = 10U; t < 15U; ++t) {
        CHECK(pal_sim_step(&g_sim_work, &g_tm_res) == PAL_OK, "ckpt_step_10_14");
    }
    {
        uint32_t t15_bytes = 0U;
        uint32_t t15_pages = 0U;
        CHECK(pal_checkpoint_measure(&g_sim_work, &t15_bytes, &t15_pages) == PAL_OK && t15_pages >= 5U,
              "ckpt_measure_t15_ok");
        fault_calls[0] = 1U;            /* Stage 1: footer invalidate partial page write */
        fault_calls[1] = 2U;            /* Stage 2: header partial page write */
        fault_calls[2] = t15_pages / 2U;/* Stage 3: mid-payload abort */
        fault_calls[3] = t15_pages;     /* Stage 4: commit footer partial page tear */
    }

    for (f_idx = 0U; f_idx < 4U; ++f_idx) {
        hctx.nv_write_calls = 0U;
        hctx.fail_nv_write_on_call = fault_calls[f_idx];
        st = pal_checkpoint_save(&hal, &layout, &g_sim_work, &sres);
        CHECK(st == PAL_ERR_IO, "ckpt_fault_injected_returns_io");
        hctx.fail_nv_write_on_call = 0U;

        best = -1;
        CHECK(pal_checkpoint_probe(&hal, &layout, slots, &best) == PAL_OK &&
              best == 0 && slots[0].valid == 1U && slots[1].valid == 0U &&
              slots[0].commit_seq == UINT64_C(1),
              "ckpt_torn_slot1_preserves_slot0");
        CHECK(pal_checkpoint_recover(&hal, &layout, &g_sim_rec, &loaded) == PAL_OK &&
              loaded.commit_seq == UINT64_C(1) && loaded.tick == 10U &&
              g_sim_rec.current_tick == 10U,
              "ckpt_recovers_prev_valid_seq1");
    }

    /* Resume from recovered seq=1 (tick 10) to tick 20 and assert bit-exact parity with uninterrupted run */
    for (t = 0U; t < 20U; ++t) {
        CHECK(pal_sim_step(&g_sim_ref, &g_tm_ref) == PAL_OK, "ckpt_uninterrupted_step");
    }
    for (t = 10U; t < 20U; ++t) {
        CHECK(pal_sim_step(&g_sim_rec, &g_tm_res) == PAL_OK, "ckpt_resumed_step");
    }
    g_pal_plat_report.uninterrupted_rng_state = g_sim_ref.rng.state;
    g_pal_plat_report.resumed_rng_state = g_sim_rec.rng.state;
    CHECK(sims_bit_equal(&g_sim_ref, &g_sim_rec), "ckpt_resumed_matches_uninterrupted_exact");

    /* Complete seq 2 (Slot 1) and seq 3 (Slot 0 wrap) + test bit-flip detection */
    CHECK(pal_checkpoint_save(&hal, &layout, &g_sim_rec, &sres) == PAL_OK &&
          sres.slot_used == 1U && sres.commit_seq == UINT64_C(2),
          "ckpt_save_seq2_slot1");
    CHECK(pal_sim_step(&g_sim_rec, &g_tm_res) == PAL_OK, "ckpt_step_20");
    CHECK(pal_checkpoint_save(&hal, &layout, &g_sim_rec, &sres) == PAL_OK &&
          sres.slot_used == 0U && sres.commit_seq == UINT64_C(3),
          "ckpt_save_seq3_wraps_slot0");

    /* Corrupt 1 payload byte inside Slot 0 and confirm automatic fallback to valid Slot 1 (seq 2)! */
    g_nv_backing[PAL_HAL_NV_PAGE_SIZE + 64U] ^= 0x01U;
    CHECK(pal_checkpoint_recover(&hal, &layout, &g_sim_rec, &loaded) == PAL_OK &&
          loaded.slot_index == 1U && loaded.commit_seq == UINT64_C(2) &&
          g_sim_rec.current_tick == 20U,
          "ckpt_bitflip_slot0_falls_back_to_slot1");

    pal_hal_deinit(&hal);
}

static void test_observer_protocol(void) {
    pal_hal_t hal;
    pal_hal_test_ctx_t hctx;
    uint8_t frame[PAL_OBS_MAX_FRAME];
    uint8_t out_pay[PAL_OBS_MAX_PAYLOAD];
    size_t flen = 0U;
    size_t sent = 0U;
    uint8_t msg_type = 0U;
    uint16_t seq = 0U;
    uint16_t plen = 0U;

    CHECK(pal_hal_test_init(&hal, &hctx, g_nv_backing, TEST_NV_BYTES, g_diag_backing, sizeof(g_diag_backing)) == PAL_OK,
          "obs_hal_init");
    CHECK(pal_hal_init(&hal) == PAL_OK, "obs_hal_enable");

    CHECK(pal_obs_emit_tick_telemetry(&hal, 42U, &g_sim_ref, &g_tm_ref, &sent) == PAL_OK &&
          sent == (size_t)(PAL_OBS_HEADER_SIZE + 48U + PAL_OBS_CRC_SIZE) &&
          hctx.diag_len == sent,
          "obs_emit_tick_frame_ok");
    CHECK(pal_obs_decode_frame(g_diag_backing, sent, &msg_type, &seq, out_pay, sizeof(out_pay), &plen) == PAL_OK &&
          msg_type == (uint8_t)PAL_OBS_MSG_TICK_SUMMARY && seq == 42U && plen == 48U,
          "obs_decode_valid_frame");

    /* Corrupt CRC -> rejected */
    frame[0] = g_diag_backing[0];
    {
        size_t i;
        for (i = 0U; i < sent; ++i) {
            frame[i] = g_diag_backing[i];
        }
    }
    frame[sent - 1U] ^= 0x80U;
    CHECK(pal_obs_decode_frame(frame, sent, &msg_type, &seq, out_pay, sizeof(out_pay), &plen) == PAL_ERR_CORRUPT,
          "obs_corrupt_crc_rejected");

    /* Encode control frame & check roundtrip */
    {
        uint8_t cmd[2] = { 1U, 0U };
        CHECK(pal_obs_encode_frame((uint8_t)PAL_OBS_MSG_CMD_SET_RUNSTATE, 7U, cmd, 2U, frame, sizeof(frame), &flen) == PAL_OK &&
              flen == 14U,
              "obs_encode_cmd_ok");
        CHECK(pal_obs_decode_frame(frame, flen, &msg_type, &seq, out_pay, sizeof(out_pay), &plen) == PAL_OK &&
              msg_type == (uint8_t)PAL_OBS_MSG_CMD_SET_RUNSTATE && seq == 7U && plen == 2U && out_pay[0] == 1U,
              "obs_decode_cmd_ok");
    }
    pal_hal_deinit(&hal);
}

int main(void) {
    g_pal_plat_report.magic = PAL_PLAT_REPORT_MAGIC;
    g_pal_plat_report.tests_run = 0U;
    g_pal_plat_report.tests_passed = 0U;
    g_pal_plat_report.tests_failed = 0U;
    g_pal_plat_report.first_fail_line = 0U;

    emu_uart_puts("PALIMPSEST HAL / ReRAM Checkpoint / TRNG / Observer Tests\n");
    test_hal_and_entropy();
    test_checkpoint_and_fault_injection();
    test_observer_protocol();

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_plat_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_plat_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_plat_report.tests_failed == 0U) ? 0 : 1;
}
