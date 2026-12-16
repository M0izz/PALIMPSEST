"""Execute M2.1.3 full simulation ELF in BaochipRig and assert bit-exact Python/C parity
across every tick, organism, cell resource, PRNG state, and Condition A-E (PAL_PRNG_PCG32_V1).
"""

from __future__ import annotations

from pathlib import Path
import struct
import sys

C_ROOT = Path(__file__).resolve().parent
PAL_ROOT = C_ROOT.parent
EMU_DIR = PAL_ROOT.parent / "dabao-sdk" / "tools" / "emu"
SRC_DIR = PAL_ROOT / "src"

sys.path.insert(0, str(EMU_DIR))
sys.path.insert(0, str(SRC_DIR))
sys.path.insert(0, str(PAL_ROOT))

from baochip_emu import BaochipRig  # noqa: E402
from palimpsest import (  # noqa: E402
    INSTRUCTION_SPECS,
    PRNG_PCG32_V1,
    EnvironmentConfig,
    Instruction,
    InterpreterConfig,
    MemoryBudgetConfig,
    Opcode,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    asymmetric_experimental_execution_profile,
    default_forager_genome,
    make_genome,
    uniform_capped_execution_profile,
    uniform_reference_execution_profile,
)
from experiments.run_m12_experiments import build_conditions, build_sim_config  # noqa: E402
from experiments.run_baseline import exploratory_mutator_genome  # noqa: E402

REP_HEAD_FMT = "<5I4II"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 40 B

TICK_FMT = "<q2Qi22I10I10I10I7I"
TICK_SIZE = struct.calcsize(TICK_FMT)  # 264 B

ORG_FMT = "<5i8I5H2B16B16b"
ORG_SIZE = struct.calcsize(ORG_FMT)  # 96 B

SCEN_HEAD_FMT = "<5Qd24I7I100iI"
SCEN_HEAD_SIZE = struct.calcsize(SCEN_HEAD_FMT)  # 576 B
SCEN_SIZE = SCEN_HEAD_SIZE + 120 * TICK_SIZE + 64 * ORG_SIZE  # 38400 B

OP_BY_IDX = tuple(Opcode(i) for i in range(10))
FAIL_REASONS = (
    "dead",
    "already_reproduced",
    "low_energy",
    "low_age",
    "max_population",
    "cell_full",
    "memory_budget",
)


def _run_py_scenarios():
    tmpls = [default_forager_genome(), exploratory_mutator_genome()]
    out = []

    # S0
    adj_prog = make_genome(
        [
            Instruction(Opcode.SENSE, 0),
            Instruction(Opcode.GATHER, 5),
            Instruction(Opcode.METABOLIZE, 5),
            Instruction(Opcode.REPRODUCE, 1),
            Instruction(Opcode.MUTATE, 1),
            Instruction(Opcode.WAIT, 0),
        ]
    )
    cfg0 = SimulationConfig(
        seed=999,
        ticks=20,
        initial_population=4,
        initial_energy=26,
        max_energy=50,
        max_lifespan=12,
        prng_backend=PRNG_PCG32_V1,
        environment=EnvironmentConfig(
            width=4,
            height=4,
            initial_cell_resources=14,
            initial_resource_jitter=3,
            max_cell_resources=20,
            replenish_rate=3,
            cell_capacity=2,
            max_population=12,
        ),
        interpreter=InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=24,
            reproduction_energy_cost=12,
            offspring_initial_energy=16,
            min_reproduction_age=1,
            mutation_rate=0.15,
        ),
        memory_budget=MemoryBudgetConfig(total_budget_bytes=1600),
    )
    sim0 = Simulation(cfg0, founder_genomes=[adj_prog])
    out.append(("S0_repro_death_20t", sim0, sim0.run()))

    # S1: extinction
    cfg1 = SimulationConfig(
        seed=31415,
        ticks=15,
        initial_population=6,
        initial_energy=12,
        max_energy=40,
        max_lifespan=40,
        prng_backend=PRNG_PCG32_V1,
        environment=EnvironmentConfig(
            width=4,
            height=4,
            initial_cell_resources=2,
            initial_resource_jitter=0,
            max_cell_resources=10,
            replenish_rate=0,
            cell_capacity=2,
            max_population=16,
        ),
    )
    sim1 = Simulation(cfg1, founder_genomes=[tmpls[0]])
    out.append(("S1_extinction_scarcity", sim1, sim1.run()))

    # S2..S6: M1.2 Conditions A..E (seed=20261215, 120 ticks, PCG32 V1)
    conds = build_conditions()
    labels = [
        "S2_condA_ref_120t",
        "S3_condB_mem8192_120t",
        "S4_condC_asym18_120t",
        "S5_condD_comb_120t",
        "S6_condE_unif4_18_120t",
    ]
    for lbl, cond in zip(labels, conds):
        cfg = build_sim_config(20261215, cond)
        cfg.prng_backend = PRNG_PCG32_V1
        sim = Simulation(cfg, founder_genomes=tmpls)
        out.append((lbl, sim, sim.run()))

    # S7: Condition D seed=1001
    cfg7 = build_sim_config(1001, conds[3])
    cfg7.prng_backend = PRNG_PCG32_V1
    sim7 = Simulation(cfg7, founder_genomes=tmpls)
    out.append(("S7_seed1001_condD_120t", sim7, sim7.run()))

    return out


def main() -> int:
    elf_path = C_ROOT / "build" / "test_sim.elf"
    if not elf_path.exists():
        print(f"FAIL: ELF not found at {elf_path}")
        return 1

    rig = BaochipRig()
    rig.max_insns = 500_000_000
    rig.load_elf(str(elf_path))
    ok = rig.run("test_done")

    print(f"Emulator executed {rig.insns} instructions; violations={len(rig.violations)}")
    if not ok or rig.violations:
        for v in rig.violations:
            print(f"FATAL VIOLATION: {v}")
        return 1

    uart_text = bytes(rig.uart_out).decode("utf-8", errors="replace")
    print("--- UART OUTPUT ---")
    print(uart_text.rstrip())
    print("-------------------")

    base = rig.sym("g_pal_sim_report")
    raw = bytes(rig.mu.mem_read(base, REP_HEAD_SIZE + 8 * SCEN_SIZE))
    head = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    magic, tests_run, tests_passed, tests_failed, first_fail_line = head[0:5]
    struct_sizes = list(head[5:9])

    assert magic == 0x50414C36, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed at line {first_fail_line}"

    py_runs = _run_py_scenarios()
    assert len(py_runs) == 8

    for s_idx, (label, py_sim, py_sum) in enumerate(py_runs):
        s_off = REP_HEAD_SIZE + s_idx * SCEN_SIZE
        sh = struct.unpack(SCEN_HEAD_FMT, raw[s_off : s_off + SCEN_HEAD_SIZE])
        c_rng_s, c_rng_i, c_cvc, c_cons, c_repl = sh[0:5]
        c_shannon = sh[5]
        u32s = sh[6:30]
        (
            c_ticks_ex,
            c_has_ext,
            c_ext_tick,
            c_fpop,
            c_ppop,
            c_births,
            c_deaths,
            c_muts,
            c_mgen,
            c_mdepth,
            c_lcnt,
            c_pmem,
            c_fmem,
            c_mfail,
            c_throt,
            c_att,
            c_exe,
            c_blk,
            c_rej,
            c_ratts,
            c_tcap,
            c_w,
            c_h,
            c_funiq,
        ) = u32s
        c_rfail_tot = list(sh[30:37])
        c_cells = list(sh[37:137])[: c_w * c_h]

        assert (c_rng_s, c_rng_i) == (py_sim.rng.state, py_sim.rng.inc), f"{label} RNG mismatch"
        assert c_ticks_ex == py_sum.ticks_executed, f"{label} ticks_executed C={c_ticks_ex} Py={py_sum.ticks_executed}"
        assert c_has_ext == (1 if py_sum.extinct_at_tick is not None else 0), f"{label} has_extinct"
        if c_has_ext:
            assert c_ext_tick == py_sum.extinct_at_tick, f"{label} extinct_at_tick"
        assert c_fpop == py_sum.final_population, f"{label} final_pop C={c_fpop} Py={py_sum.final_population}"
        assert c_ppop == py_sum.peak_population, f"{label} peak_pop"
        assert c_births == py_sum.total_births, f"{label} births C={c_births} Py={py_sum.total_births}"
        assert c_deaths == py_sum.total_deaths, f"{label} deaths"
        assert c_muts == py_sum.total_mutations, f"{label} mutations C={c_muts} Py={py_sum.total_mutations}"
        assert c_mgen == py_sum.max_generation_reached, f"{label} max_gen"
        assert c_mdepth == py_sum.max_lineage_depth, f"{label} max_depth"
        assert c_lcnt == len(py_sim.lineage.nodes), f"{label} lineage_count"
        assert c_cvc == py_sum.cumulative_virtual_execution_cost, f"{label} vcost C={c_cvc} Py={py_sum.cumulative_virtual_execution_cost}"
        assert c_cons == py_sum.total_resources_consumed, f"{label} consumed"
        assert c_repl == py_sum.total_resources_replenished, f"{label} replenished"
        assert c_pmem == py_sum.peak_memory_used_bytes, f"{label} peak_mem C={c_pmem} Py={py_sum.peak_memory_used_bytes}"
        assert c_fmem == py_sum.final_memory_used_bytes, f"{label} final_mem"
        assert c_mfail == py_sum.total_memory_allocation_failures, f"{label} mem_fails"
        assert c_throt == py_sum.total_execution_budget_throttles, f"{label} throttles"
        assert c_att == py_sum.total_instructions_attempted, f"{label} attempted"
        assert c_exe == py_sum.total_instructions_executed, f"{label} executed"
        assert c_blk == py_sum.total_instructions_blocked_by_budget, f"{label} blocked"
        assert c_rej == py_sum.total_instructions_rejected_by_energy, f"{label} rejected"
        assert c_ratts == py_sum.total_reproduction_attempts, f"{label} repro_attempts"

        py_rfail_tot = [py_sum.total_reproduction_failures_by_reason.get(r, 0) for r in FAIL_REASONS]
        assert c_rfail_tot == py_rfail_tot, f"{label} repro_fail_counts C={c_rfail_tot} Py={py_rfail_tot}"

        py_cells = [py_sim.env.cell_at(x, y).resources for y in range(c_h) for x in range(c_w)]
        assert c_cells == py_cells, f"{label} final cell resources"

        last_tm = py_sum.tick_history[-1]
        assert c_funiq == last_tm.unique_genomes, f"{label} final unique genomes"
        assert abs(c_shannon - last_tm.shannon_diversity) <= 1e-9, (
            f"{label} shannon C={c_shannon} Py={last_tm.shannon_diversity}"
        )

        # Every single tick comparison
        assert c_tcap == len(py_sum.tick_history)
        t_base = s_off + SCEN_HEAD_SIZE
        for t_idx, pm in enumerate(py_sum.tick_history):
            to = t_base + t_idx * TICK_SIZE
            tu = struct.unpack(TICK_FMT, raw[to : to + TICK_SIZE])
            t_esum, t_cvc, t_totenv = tu[0:3]
            t_medx2 = tu[3]
            t_vals = tu[4:26]
            t_icnts = list(tu[26:36])
            t_tcnts = list(tu[36:46])
            t_rcnts = list(tu[46:56])
            t_rfcnts = list(tu[56:63])

            (
                ctick,
                cpop,
                cbirths,
                cdeaths,
                cd_e,
                cd_l,
                c_glsum,
                c_uniq,
                c_mld,
                c_tvc,
                c_rcons,
                c_rrep,
                c_mused,
                c_pmtick,
                c_mfcum,
                c_thrt,
                c_att_t,
                c_exe_t,
                c_blk_t,
                c_rej_t,
                c_ra_t,
                c_rs_t,
            ) = t_vals

            assert ctick == pm.tick, f"{label} t={t_idx} tick"
            assert cpop == pm.population, f"{label} t={t_idx} pop C={cpop} Py={pm.population}"
            assert cbirths == pm.births, f"{label} t={t_idx} births C={cbirths} Py={pm.births}"
            assert cdeaths == pm.deaths, f"{label} t={t_idx} deaths"
            assert cd_e == pm.deaths_by_energy and cd_l == pm.deaths_by_lifespan
            assert abs((t_esum / cpop if cpop else 0.0) - pm.mean_energy) <= 1e-9, f"{label} t={t_idx} mean_energy"
            assert abs((t_medx2 / 2.0) - pm.median_energy) <= 1e-12, f"{label} t={t_idx} median"
            assert abs((c_glsum / cpop if cpop else 0.0) - pm.mean_genome_length) <= 1e-9
            assert c_uniq == pm.unique_genomes, f"{label} t={t_idx} uniq"
            assert c_mld == pm.max_lineage_depth, f"{label} t={t_idx} depth"
            assert c_tvc == pm.total_virtual_execution_cost, f"{label} t={t_idx} tick_vcost"
            assert t_cvc == pm.cumulative_virtual_execution_cost, f"{label} t={t_idx} cum_vcost"
            assert c_rcons == pm.resources_consumed_tick and c_rrep == pm.resources_replenished_tick
            assert t_totenv == pm.total_env_resources, f"{label} t={t_idx} total_env_res"
            assert c_mused == pm.memory_used_bytes, f"{label} t={t_idx} mem_used"
            assert c_pmtick == pm.peak_memory_used_bytes_tick, f"{label} t={t_idx} peak_mem_tick"
            assert c_mfcum == pm.memory_allocation_failures_cumulative, f"{label} t={t_idx} mem_fails"
            assert c_thrt == pm.execution_budget_throttles_tick
            assert c_att_t == pm.instructions_attempted_tick
            assert c_exe_t == pm.instructions_executed_tick
            assert c_blk_t == pm.instructions_blocked_by_budget_tick
            assert c_rej_t == pm.instructions_rejected_by_energy_tick
            assert c_ra_t == pm.reproduction_attempts_tick and c_rs_t == pm.reproduction_successes_tick
            assert t_icnts == [pm.instruction_counts.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
            assert t_tcnts == [pm.throttled_instruction_counts_tick.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
            assert t_rcnts == [pm.energy_rejected_instruction_counts_tick.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
            assert t_rfcnts == [pm.reproduction_failures_by_reason_tick.get(r, 0) for r in FAIL_REASONS]

        # Compare ALL final living organisms in exact order!
        o_base = t_base + 120 * TICK_SIZE
        assert c_fpop == len(py_sim.living)
        for o_idx, po in enumerate(py_sim.living):
            oo = o_base + o_idx * ORG_SIZE
            ou = struct.unpack(ORG_FMT, raw[oo : oo + ORG_SIZE])
            c_oid, c_pid, c_e, c_sr, c_rs = ou[0:5]
            c_age, c_ec, c_vct, c_gen, c_rc, c_ra, c_rf, c_mc = ou[5:13]
            c_gx, c_gy, c_pc, c_glen, c_imc = ou[13:18]
            c_al, c_hlt = ou[18:20]
            c_ops = list(ou[20:36])[:c_glen]
            c_opnds = list(ou[36:52])[:c_glen]

            assert c_oid == po.organism_id, f"{label} org[{o_idx}] id"
            assert c_pid == (po.parent_id or 0), f"{label} org[{o_idx}] parent_id"
            assert c_e == po.energy and c_sr == po.stored_resources and c_rs == po.r_sense
            assert c_age == po.age and c_ec == po.execution_count and c_vct == po.virtual_cost_total
            assert c_gen == po.generation
            assert c_rc == po.reproduction_count and c_ra == po.reproduction_attempts and c_rf == po.reproduction_failures
            assert c_mc == len(po.mutation_history)
            assert (c_gx, c_gy) == (po.x, po.y) and c_pc == po.pc and c_glen == len(po.genome)
            assert c_al == 1 and c_hlt == (1 if po.permanently_halted else 0)
            assert list(zip(c_ops, c_opnds)) == [(int(i.opcode), i.operand) for i in po.genome]

        print(
            f"[MATCH] {label:24s}: ticks={c_ticks_ex:3d} pop={c_fpop:2d} births={c_births:3d} "
            f"deaths={c_deaths:3d} muts={c_muts:3d} vcost={c_cvc:6d} shannon={c_shannon:.4f} rng=0x{c_rng_s:016X}"
        )

    print(f"C Simulation Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    print("Simulation Struct Sizes (RV32 / ILP32):")
    for nm, sz in zip(
        ["pal_sim_config_t", "pal_sim_t", "pal_tick_metrics_t", "pal_run_summary_t"],
        struct_sizes,
    ):
        print(f"  sizeof({nm}) = {sz} B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
