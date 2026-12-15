#include <stddef.h>
#include "palimpsest/pal_limits.h"
#include "palimpsest/pal_types.h"
#include "palimpsest/pal_prng.h"
#include "palimpsest/pal_isa.h"
#include "palimpsest/pal_genome.h"
#include "palimpsest/pal_env.h"
#include "palimpsest/pal_organism.h"
#include "palimpsest/pal_mutate.h"
#include "palimpsest/pal_interp.h"
#include "emu_uart.h"

#define PAL_INTERP_REPORT_MAGIC UINT32_C(0x50414C34) /* "PAL4" */
#define PAL_INTERP_NUM_FIXTURES 16U

typedef struct {
    int32_t  energy;
    int32_t  stored_resources;
    int32_t  r_sense;
    int32_t  env_total_resources;
    uint32_t age;
    uint32_t death_tick;
    uint32_t execution_count;
    uint32_t virtual_cost_total;
    uint32_t mutation_count;
    uint32_t tick_virtual_cost;
    uint32_t insns_attempted;
    uint32_t insns_executed;
    uint32_t insns_blocked;
    uint32_t insns_rejected_energy;
    uint64_t env_total_consumed;
    uint64_t rng_state;
    uint64_t rng_inc;
    uint16_t grid_x;
    uint16_t grid_y;
    uint16_t pc;
    uint16_t genome_len;
    uint8_t  alive;
    uint8_t  permanently_halted;
    uint8_t  death_cause;
    uint8_t  throttled_flag;
    uint8_t  opcodes[16];
    int8_t   operands[16];
    uint32_t insn_counts[PAL_NUM_OPCODES];
    uint32_t throttled_counts[PAL_NUM_OPCODES];
    uint32_t rejected_counts[PAL_NUM_OPCODES];
    int32_t  cell_resources[16];
    uint32_t _snap_pad;
} pal_interp_snap_t;

typedef struct {
    uint32_t          magic;
    uint32_t          tests_run;
    uint32_t          tests_passed;
    uint32_t          tests_failed;
    uint32_t          first_fail_line;
    uint32_t          struct_sizes[3];
    uint32_t          err_bad_op;
    uint32_t          err_empty_len;
    uint32_t          err_bad_cfg;
    uint32_t          err_oob_org;
    uint32_t          err_ovf_exec;
    uint32_t          _pad;
    pal_interp_snap_t fixtures[PAL_INTERP_NUM_FIXTURES];
} pal_interp_report_t;

volatile pal_interp_report_t g_pal_interp_report;
static pal_environment_t g_test_env;

static void check(bool cond, const char *name, uint32_t line) {
    g_pal_interp_report.tests_run++;
    if (cond) {
        g_pal_interp_report.tests_passed++;
        emu_uart_puts("PASS ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    } else {
        g_pal_interp_report.tests_failed++;
        if (g_pal_interp_report.first_fail_line == 0U) {
            g_pal_interp_report.first_fail_line = line;
        }
        emu_uart_puts("FAIL ");
        emu_uart_puts(name);
        emu_uart_puts("\n");
    }
}

#define CHECK(cond, name) check((cond), (name), (uint32_t)__LINE__)

static void make_4x4_env(int32_t cell_res, bool toroidal, pal_prng_t *rng) {
    pal_env_config_t ecfg;
    pal_env_config_default(&ecfg);
    ecfg.width = 4U;
    ecfg.height = 4U;
    ecfg.initial_cell_resources = cell_res;
    ecfg.initial_resource_jitter = 0;
    ecfg.max_cell_resources = 20;
    ecfg.replenish_rate = 0;
    ecfg.cell_capacity = 3U;
    ecfg.max_population = 16U;
    ecfg.max_gather_per_op = 5;
    ecfg.max_cargo_resources = 12;
    ecfg.energy_per_resource = 3;
    ecfg.toroidal = toroidal ? 1U : 0U;
    (void)pal_env_init(&g_test_env, &ecfg, rng);
}

static void init_org_with_genome(
    pal_organism_t *org,
    pal_genome_t *genome,
    const pal_instruction_t *insns,
    size_t len,
    int32_t energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y
) {
    (void)pal_genome_init(genome, insns, len, 1U, 64U);
    (void)pal_organism_init_founder(org, 1, 0U, energy, max_energy, max_lifespan, x, y);
    (void)pal_env_add_occupant(&g_test_env, org->organism_id, org->genome_slot, x, y);
}

static void record_snap(
    size_t idx,
    const pal_organism_t *org,
    const pal_genome_t *genome,
    const pal_environment_t *env,
    const pal_exec_result_t *res,
    const pal_prng_t *rng
) {
    volatile pal_interp_snap_t *s = &g_pal_interp_report.fixtures[idx];
    size_t i;
    size_t nc;
    s->energy = org->energy;
    s->stored_resources = org->stored_resources;
    s->r_sense = org->r_sense;
    s->env_total_resources = (int32_t)pal_env_total_resources(env);
    s->age = org->age;
    s->death_tick = org->death_tick;
    s->execution_count = org->execution_count;
    s->virtual_cost_total = org->virtual_cost_total;
    s->mutation_count = org->mutation_count;
    s->tick_virtual_cost = res->virtual_cost;
    s->insns_attempted = res->instructions_attempted;
    s->insns_executed = res->instructions_executed;
    s->insns_blocked = res->instructions_blocked_by_budget;
    s->insns_rejected_energy = res->instructions_rejected_by_energy;
    s->env_total_consumed = env->total_resources_consumed;
    s->rng_state = rng->state;
    s->rng_inc = rng->inc;
    s->grid_x = org->grid_x;
    s->grid_y = org->grid_y;
    s->pc = org->pc;
    s->genome_len = genome->length;
    s->alive = org->alive;
    s->permanently_halted = org->permanently_halted;
    s->death_cause = org->death_cause;
    s->throttled_flag = res->throttled_by_execution_budget;
    for (i = 0U; i < 16U; ++i) {
        if (i < (size_t)genome->length) {
            s->opcodes[i] = genome->code[i].opcode;
            s->operands[i] = genome->code[i].operand;
        } else {
            s->opcodes[i] = 0U;
            s->operands[i] = 0;
        }
    }
    for (i = 0U; i < (size_t)PAL_NUM_OPCODES; ++i) {
        s->insn_counts[i] = res->instruction_counts[i];
        s->throttled_counts[i] = res->throttled_instruction_counts[i];
        s->rejected_counts[i] = res->energy_rejected_instruction_counts[i];
    }
    nc = (size_t)env->config.width * (size_t)env->config.height;
    if (nc > 16U) {
        nc = 16U;
    }
    for (i = 0U; i < 16U; ++i) {
        s->cell_resources[i] = (i < nc) ? env->cells[i].resources : 0;
    }
    s->_snap_pad = 0U;
}

int main(void) {
    pal_interp_config_t icfg;
    pal_exec_cost_profile_t prof;
    pal_organism_t org;
    pal_genome_t genome;
    pal_exec_result_t res;
    pal_prng_t rng;
    pal_status_t st;

    g_pal_interp_report.magic = PAL_INTERP_REPORT_MAGIC;
    g_pal_interp_report.tests_run = 0U;
    g_pal_interp_report.tests_passed = 0U;
    g_pal_interp_report.tests_failed = 0U;
    g_pal_interp_report.first_fail_line = 0U;
    g_pal_interp_report.struct_sizes[0] = (uint32_t)sizeof(pal_exec_cost_profile_t);
    g_pal_interp_report.struct_sizes[1] = (uint32_t)sizeof(pal_interp_config_t);
    g_pal_interp_report.struct_sizes[2] = (uint32_t)sizeof(pal_exec_result_t);

    emu_uart_puts("PALIMPSEST M2.1.2 C99 Interpreter Engine Tests\n");

    CHECK(sizeof(pal_exec_cost_profile_t) == 48U, "sizeof_exec_profile_48");
    CHECK(sizeof(pal_interp_config_t) == 16U, "sizeof_interp_config_16");
    CHECK(sizeof(pal_exec_result_t) == 148U, "sizeof_exec_result_148");

    /* F0: NOOP budget wrap + basal cost (NOOP x 4, max_insns=5, energy=100) */
    {
        pal_instruction_t prog[4] = {
            { PAL_OP_NOOP, 0 }, { PAL_OP_NOOP, 0 }, { PAL_OP_NOOP, 0 }, { PAL_OP_NOOP, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(101));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 4U, 100, 100, 20U, 1U, 1U);
        pal_interp_config_default(&icfg);
        icfg.max_instructions_per_tick = 5U;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.energy == 94 && org.pc == 1U && res.instructions_executed == 5U, "f0_noop_budget_wrap");
        record_snap(0U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F1: SENSE(0..3) + MOVE(4) + GATHER(4) + METABOLIZE(3) + HALT(0) */
    {
        pal_instruction_t prog[5] = {
            { PAL_OP_SENSE, 2 },
            { PAL_OP_MOVE, 4 },
            { PAL_OP_GATHER, 4 },
            { PAL_OP_METABOLIZE, 3 },
            { PAL_OP_HALT, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(7));
        make_4x4_env(2, false, &rng);
        g_test_env.config.energy_per_resource = 4;
        g_test_env.cells[1U * 4U + 2U].resources = 15; /* East cell (2,1) */
        init_org_with_genome(&org, &genome, prog, 5U, 20, 40, 20U, 1U, 1U);
        pal_interp_config_default(&icfg);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.grid_x == 2U && org.grid_y == 1U && org.energy == 26 && org.stored_resources == 1 && org.pc == 0U, "f1_sense_move_gather_metab_halt");
        record_snap(1U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F2: SENSE(0), SENSE(1), SENSE(3) + SKIP_IF(0..3) + WAIT(0) */
    {
        pal_instruction_t prog[8] = {
            { PAL_OP_SENSE, 0 },   /* r_sense = cell.resources = 10 -> nonzero */
            { PAL_OP_SKIP_IF, 1 }, /* r_sense > 0 -> skip NOOP */
            { PAL_OP_NOOP, 0 },    /* skipped */
            { PAL_OP_SENSE, 1 },   /* r_sense = occupants = 2 */
            { PAL_OP_SKIP_IF, 2 }, /* stored_resources == 0 -> skip NOOP */
            { PAL_OP_NOOP, 0 },    /* skipped */
            { PAL_OP_SENSE, 3 },   /* r_sense = org.energy */
            { PAL_OP_WAIT, 0 }     /* yield, pc -> 0 */
        };
        pal_prng_seed(&rng, UINT64_C(15));
        make_4x4_env(10, false, &rng);
        (void)pal_env_add_occupant(&g_test_env, 99, 1U, 1U, 1U); /* second occupant in (1,1) */
        init_org_with_genome(&org, &genome, prog, 8U, 35, 50, 20U, 1U, 1U);
        pal_interp_config_default(&icfg);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && res.instructions_executed == 6U && org.pc == 0U && org.r_sense == org.energy, "f2_sense_skip_wait");
        record_snap(2U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F3: Toroidal MOVE(0,1,2,3) & blocked full-cell / bounded border MOVE */
    {
        pal_instruction_t prog[4] = {
            { PAL_OP_MOVE, 3 }, /* (0,0) West -> (3,0) on 4x4 toroidal */
            { PAL_OP_MOVE, 0 }, /* (3,0) North -> (3,3) */
            { PAL_OP_MOVE, 1 }, /* (3,3) East -> (0,3) */
            { PAL_OP_HALT, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(22));
        make_4x4_env(5, true, &rng);
        init_org_with_genome(&org, &genome, prog, 4U, 20, 40, 10U, 0U, 0U);
        pal_interp_config_default(&icfg);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.grid_x == 0U && org.grid_y == 3U, "f3_toroidal_move_wrap");
        record_snap(3U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F4: GATHER cargo exhaustion & METABOLIZE energy cap clamping */
    {
        pal_instruction_t prog[4] = {
            { PAL_OP_GATHER, 16 },     /* max_cargo=5 -> takes 5 from cell(20->15) */
            { PAL_OP_GATHER, 16 },     /* cargo full (room=0) -> takes 0, cell stays 15 */
            { PAL_OP_METABOLIZE, 0 },  /* 5 * 4 = 20 -> 15 - 1(basal) - 1 - 1 - 1 + 20 = 31 -> clamp 20 */
            { PAL_OP_HALT, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(1));
        make_4x4_env(20, false, &rng);
        g_test_env.config.max_gather_per_op = 6;
        g_test_env.config.max_cargo_resources = 5;
        g_test_env.config.energy_per_resource = 4;
        init_org_with_genome(&org, &genome, prog, 4U, 15, 20, 10U, 0U, 0U);
        pal_interp_config_default(&icfg);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.energy == 20 && org.stored_resources == 0 && g_test_env.cells[0].resources == 15, "f4_cargo_and_energy_caps");
        record_snap(4U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F5: Combined genome incl. MUTATE(0) + REPRODUCE(0) (unspawning age=0/low_energy in Py) across 2 ticks */
    {
        pal_instruction_t prog[6] = {
            { PAL_OP_MUTATE, 0 },
            { PAL_OP_SENSE, 0 },
            { PAL_OP_GATHER, 0 },
            { PAL_OP_METABOLIZE, 0 },
            { PAL_OP_REPRODUCE, 0 },
            { PAL_OP_WAIT, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(20261215));
        make_4x4_env(6, false, &rng);
        init_org_with_genome(&org, &genome, prog, 6U, 20, 60, 20U, 1U, 1U);
        pal_interp_config_default(&icfg);
        icfg.reproduction_energy_threshold = 40; /* above energy so Python repro fails low_energy without spawning */
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.mutation_count == 1U, "f5_combined_mutate_repro_tick0");
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 1U, NULL, &res);
        CHECK(st == PAL_OK && org.age == 2U, "f5_combined_tick1");
        record_snap(5U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F6: Permanently halted organism over 2 ticks (tick 0 halts; tick 1 executes 0, pays basal, ages) */
    {
        pal_instruction_t prog[3] = {
            { PAL_OP_NOOP, 0 },
            { PAL_OP_HALT, 1 },
            { PAL_OP_MOVE, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(42));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 3U, 10, 40, 10U, 0U, 0U);
        pal_interp_config_default(&icfg);
        (void)pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 1U, NULL, &res);
        CHECK(st == PAL_OK && org.permanently_halted == 1U && res.instructions_executed == 0U && org.energy == 7 && org.age == 2U, "f6_perm_halt_2ticks");
        record_snap(6U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F7: PC wrap + pre-normalized PC >= len + SKIP_IF at final index (len=3, pc=2) */
    {
        pal_instruction_t prog[3] = {
            { PAL_OP_NOOP, 0 },
            { PAL_OP_NOOP, 0 },
            { PAL_OP_SKIP_IF, 0 } /* r_sense == 0 -> +2 wrap: (2+2)%3=1 -> NOOP -> 2 -> SKIP_IF -> 1 */
        };
        pal_prng_seed(&rng, UINT64_C(5));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 3U, 20, 40, 10U, 0U, 0U);
        org.pc = 5U; /* 5 % 3 == 2! */
        pal_interp_config_default(&icfg);
        icfg.max_instructions_per_tick = 3U;
        icfg.basal_metabolic_cost = 0;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && org.pc == 1U && res.instructions_executed == 3U, "f7_pc_oob_wrap_skip");
        record_snap(7U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F8: Basal metabolic starvation (energy == basal_cost -> killed before loop, attempted=0) */
    {
        pal_instruction_t prog[1] = { { PAL_OP_WAIT, 0 } };
        pal_prng_seed(&rng, UINT64_C(9));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 1U, 1, 20, 10U, 0U, 0U);
        pal_interp_config_default(&icfg);
        icfg.basal_metabolic_cost = 1;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 7U, NULL, &res);
        CHECK(st == PAL_OK && org.alive == 0U && org.death_cause == (uint8_t)PAL_DEATH_ENERGY_EXHAUSTED && org.death_tick == 7U && res.instructions_attempted == 0U, "f8_basal_starvation");
        record_snap(8U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F9: Decode energy rejection (NOOP energy=1 then MOVE energy=2 rejected at energy=1) */
    {
        pal_instruction_t prog[2] = { { PAL_OP_NOOP, 0 }, { PAL_OP_MOVE, 0 } };
        pal_prng_seed(&rng, UINT64_C(9));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 2U, 3, 20, 10U, 1U, 1U);
        pal_interp_config_default(&icfg);
        pal_exec_cost_profile_asymmetric(&prof, 25U);
        st = pal_interp_execute_tick(&icfg, &prof, &org, &genome, &g_test_env, &rng, 4U, NULL, &res);
        CHECK(st == PAL_OK && org.alive == 0U && res.instructions_attempted == 2U && res.instructions_executed == 1U && res.instructions_rejected_by_energy == 1U && res.energy_rejected_instruction_counts[PAL_OP_MOVE] == 1U, "f9_decode_energy_reject");
        record_snap(9U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F10: Post-instruction zero-energy death on MOVE (basal=1, energy=3 -> MOVE uses remaining 2 -> dies) */
    {
        pal_instruction_t prog[2] = { { PAL_OP_MOVE, 1 }, { PAL_OP_WAIT, 0 } };
        pal_prng_seed(&rng, UINT64_C(9));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 2U, 3, 20, 10U, 1U, 1U);
        pal_interp_config_default(&icfg);
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 2U, NULL, &res);
        CHECK(st == PAL_OK && org.alive == 0U && org.grid_x == 2U && res.instructions_executed == 1U && org.age == 0U, "f10_post_op_zero_energy_death");
        record_snap(10U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F11: Asymmetric execution budget throttling across 2 ticks (budget=8: NOOP=1 + GATHER=3, blocks MOVE=7) */
    {
        pal_instruction_t prog[3] = {
            { PAL_OP_NOOP, 0 }, { PAL_OP_GATHER, 1 }, { PAL_OP_MOVE, 1 }
        };
        pal_prng_seed(&rng, UINT64_C(1));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 3U, 20, 40, 40U, 0U, 0U);
        pal_interp_config_default(&icfg);
        pal_exec_cost_profile_asymmetric(&prof, 8U);
        st = pal_interp_execute_tick(&icfg, &prof, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && res.throttled_by_execution_budget == 1U && res.throttled_instruction_counts[PAL_OP_MOVE] == 1U && org.pc == 2U && org.energy == 17, "f11_asym_budget_throttle");
        record_snap(11U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F12: Uniform capped execution budget (op_cost=4, budget=18 -> 4 executed = 16, 5th blocked) */
    {
        pal_instruction_t prog[6] = {
            { PAL_OP_NOOP, 0 }, { PAL_OP_GATHER, 1 }, { PAL_OP_METABOLIZE, 1 },
            { PAL_OP_SENSE, 0 }, { PAL_OP_MOVE, 1 }, { PAL_OP_HALT, 0 }
        };
        pal_prng_seed(&rng, UINT64_C(1));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 6U, 30, 50, 40U, 0U, 0U);
        pal_interp_config_default(&icfg);
        pal_exec_cost_profile_uniform_capped(&prof, 4U, 18U);
        st = pal_interp_execute_tick(&icfg, &prof, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        CHECK(st == PAL_OK && res.instructions_executed == 4U && res.instructions_blocked_by_budget == 1U && res.virtual_cost == 16U && org.pc == 4U, "f12_uniform_capped_throttle");
        record_snap(12U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F13: Zero energy on WAIT with basal=0 -> executes WAIT once, then killed post-op */
    {
        pal_instruction_t prog[2] = { { PAL_OP_WAIT, 0 }, { PAL_OP_NOOP, 0 } };
        pal_prng_seed(&rng, UINT64_C(3));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 2U, 1, 20, 10U, 0U, 0U);
        org.energy = 0; /* Set after valid founder construction to simulate zero-energy entry */
        pal_interp_config_default(&icfg);
        icfg.basal_metabolic_cost = 0;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 1U, NULL, &res);
        CHECK(st == PAL_OK && res.instructions_executed == 1U && org.alive == 0U && org.pc == 1U && org.age == 0U, "f13_zero_energy_wait_death");
        record_snap(13U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F14: Lifespan death exact tick boundary (max_lifespan=3 over 3 consecutive ticks) */
    {
        pal_instruction_t prog[1] = { { PAL_OP_WAIT, 0 } };
        uint32_t t;
        pal_prng_seed(&rng, UINT64_C(3));
        make_4x4_env(10, false, &rng);
        init_org_with_genome(&org, &genome, prog, 1U, 50, 50, 3U, 0U, 0U);
        pal_interp_config_default(&icfg);
        for (t = 0U; t < 3U; ++t) {
            st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, t, NULL, &res);
            CHECK(st == PAL_OK, "f14_tick_ok");
        }
        CHECK(org.alive == 0U && org.death_cause == (uint8_t)PAL_DEATH_LIFESPAN_REACHED && org.death_tick == 2U && org.age == 3U, "f14_lifespan_death");
        record_snap(14U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* F15: Multi-tick default forager crossing SKIP_IF(3) threshold across 4 consecutive ticks */
    {
        pal_prng_seed(&rng, UINT64_C(20261215));
        make_4x4_env(2, false, &rng);
        g_test_env.config.energy_per_resource = 5;
        g_test_env.cells[1U * 4U + 2U].resources = 10; /* (2,1) */
        g_test_env.cells[2U * 4U + 2U].resources = 18; /* (2,2) */
        (void)pal_genome_init_default_forager(&genome);
        (void)pal_organism_init_founder(&org, 1, 0U, 15, 60, 20U, 1U, 1U);
        (void)pal_env_add_occupant(&g_test_env, org.organism_id, org.genome_slot, 1U, 1U);
        pal_interp_config_default(&icfg);
        icfg.reproduction_energy_threshold = 30;
        {
            uint32_t t;
            for (t = 0U; t < 4U; ++t) {
                st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, t, NULL, &res);
                CHECK(st == PAL_OK, "f15_forager_step_ok");
            }
        }
        CHECK(org.alive == 1U && org.age == 4U && res.instruction_counts[PAL_OP_REPRODUCE] >= 1U, "f15_forager_crosses_skip_if3");
        record_snap(15U, &org, &genome, &g_test_env, &res, &rng);
    }

    /* Error & boundary unit checks (non-mutation on error, dead org, MOVE blocked, overflow boundaries) */
    {
        int32_t saved_e;
        /* Invalid opcode / out-of-range operand */
        pal_prng_seed(&rng, UINT64_C(1));
        make_4x4_env(10, false, &rng);
        (void)pal_genome_init_default_forager(&genome);
        (void)pal_organism_init_founder(&org, 1, 0U, 20, 40, 20U, 0U, 0U);
        genome.code[0].opcode = PAL_OP_MOVE;
        genome.code[0].operand = 99;
        saved_e = org.energy;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        g_pal_interp_report.err_bad_op = (uint32_t)st;
        CHECK(st == PAL_ERR_INVALID_OPERAND && org.energy == saved_e && org.reproduced_this_tick == 0U, "err_invalid_operand_preserves_state");

        /* Empty genome (length=0) */
        genome.length = 0U;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        g_pal_interp_report.err_empty_len = (uint32_t)st;
        CHECK(st == PAL_ERR_GENOME_LENGTH && org.energy == saved_e, "err_empty_genome_rejected");

        /* Invalid config */
        (void)pal_genome_init_default_forager(&genome);
        pal_interp_config_default(&icfg);
        icfg.max_instructions_per_tick = 0U;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        g_pal_interp_report.err_bad_cfg = (uint32_t)st;
        CHECK(st == PAL_ERR_INVALID_ARG, "err_zero_budget_config_rejected");

        /* Out-of-bounds organism position */
        pal_interp_config_default(&icfg);
        org.grid_x = 9U;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        g_pal_interp_report.err_oob_org = (uint32_t)st;
        CHECK(st == PAL_ERR_OUT_OF_BOUNDS && org.energy == saved_e, "err_oob_org_rejected");

        /* Overflow boundary: execution_count == UINT32_MAX rejected BEFORE deducting instruction energy */
        org.grid_x = 0U;
        org.execution_count = UINT32_MAX;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
        g_pal_interp_report.err_ovf_exec = (uint32_t)st;
        CHECK(st == PAL_ERR_OVERFLOW && org.energy == (saved_e - icfg.basal_metabolic_cost), "err_exec_count_overflow_before_decode_deduct");

        /* Overflow boundary: METABOLIZE large energy_per_resource clamps without signed overflow */
        {
            pal_instruction_t mprog[1] = { { PAL_OP_METABOLIZE, 0 } };
            make_4x4_env(10, false, &rng);
            g_test_env.config.energy_per_resource = 1000000000; /* 1e9 * 10 > INT32_MAX */
            init_org_with_genome(&org, &genome, mprog, 1U, 10, PAL_MAX_ENERGY_VAL, 10U, 0U, 0U);
            org.stored_resources = 10;
            pal_interp_config_default(&icfg);
            icfg.max_instructions_per_tick = 1U;
            st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
            CHECK(st == PAL_OK && org.energy == PAL_MAX_ENERGY_VAL && org.stored_resources == 0, "metab_huge_mult_clamped_no_ovf");
        }

        /* Overflow boundary: total_resources_consumed == UINT64_MAX cleanly caught */
        {
            int32_t taken = 0;
            g_test_env.total_resources_consumed = UINT64_MAX;
            st = pal_env_harvest(&g_test_env, 0U, 0U, 5, &taken);
            CHECK(st == PAL_ERR_OVERFLOW, "harvest_u64_overflow_rejected");
        }

        /* Dead organism on entry: no-op */
        org.alive = 0U;
        saved_e = org.energy;
        st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 5U, NULL, &res);
        CHECK(st == PAL_OK && org.energy == saved_e && res.instructions_attempted == 0U, "dead_org_noop");

        /* Bounded grid edge & full target cell block MOVE cleanly */
        {
            pal_instruction_t mprog[2] = { { PAL_OP_MOVE, 0 }, { PAL_OP_MOVE, 1 } };
            make_4x4_env(10, false, &rng);
            g_test_env.config.cell_capacity = 1U;
            init_org_with_genome(&org, &genome, mprog, 2U, 20, 40, 10U, 0U, 0U);
            (void)pal_env_add_occupant(&g_test_env, 77, 1U, 1U, 0U); /* fill East (1,0) */
            icfg.max_instructions_per_tick = 2U;
            st = pal_interp_execute_tick(&icfg, NULL, &org, &genome, &g_test_env, &rng, 0U, NULL, &res);
            CHECK(st == PAL_OK && org.grid_x == 0U && org.grid_y == 0U && org.energy == 15, "move_blocked_border_and_full_cell");
        }
    }

    emu_uart_puts("SUMMARY: passed=");
    emu_uart_put_u32(g_pal_interp_report.tests_passed);
    emu_uart_puts(" failed=");
    emu_uart_put_u32(g_pal_interp_report.tests_failed);
    emu_uart_puts("\n");

    return (g_pal_interp_report.tests_failed == 0U) ? 0 : 1;
}
