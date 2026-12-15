"""Execute compiled M2.1.2 interpreter RV32 ELF in M0.2 Baochip emulator
and assert bit-exact cross-language VM conformance against Python (PAL_PRNG_PCG32_V1).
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
    Environment,
    EnvironmentConfig,
    ExecutionCostProfile,
    Instruction,
    Interpreter,
    InterpreterConfig,
    Opcode,
    Organism,
    Pcg32Random,
    Provenance,
    ReproductionConfig,
    TrackedParameter,
    asymmetric_experimental_execution_profile,
    default_forager_genome,
    make_genome,
    uniform_capped_execution_profile,
)

# Exact RV32 ILP32 layout matching pal_interp_snap_t (312 B) & pal_interp_report_t header (56 B)
SNAP_FMT = "<4i10I3Q4H4B16B16b10I10I10I16iI"
SNAP_SIZE = struct.calcsize(SNAP_FMT)  # 312 B
REP_HEAD_FMT = "<5I3I5I4x"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 56 B

DEATH_CAUSE_TO_INT = {None: 0, "energy_exhausted": 1, "lifespan_reached": 2}
OP_BY_IDX = tuple(Opcode(i) for i in range(10))


def _make_py_env(seed: int, cell_res: int = 10, toroidal: bool = False, **kw) -> tuple[Environment, Pcg32Random]:
    rng = Pcg32Random(seed)
    cfg = EnvironmentConfig(
        width=4,
        height=4,
        initial_cell_resources=cell_res,
        initial_resource_jitter=0,
        max_cell_resources=20,
        replenish_rate=0,
        cell_capacity=3,
        max_population=16,
        max_gather_per_op=kw.get("max_gather_per_op", 5),
        max_cargo_resources=kw.get("max_cargo_resources", 12),
        energy_per_resource=kw.get("energy_per_resource", 3),
        toroidal=toroidal,
    )
    return Environment(cfg, rng), rng


def _run_py_ticks(
    genome,
    env: Environment,
    rng: Pcg32Random,
    energy: int,
    max_energy: int,
    max_lifespan: int,
    x: int,
    y: int,
    ticks: int = 1,
    max_insns: int = 16,
    basal: int = 1,
    repro_thresh: int = 30,
    min_repro_age: int = 2,
    exec_profile: ExecutionCostProfile | None = None,
    init_pc: int = 0,
):
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=max_insns, basal_metabolic_cost=basal),
        ReproductionConfig(
            reproduction_energy_threshold=repro_thresh,
            min_reproduction_age=min_repro_age,
        ),
        execution_profile=exec_profile,
    )
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=genome,
        energy=energy,
        max_energy=max_energy,
        max_lifespan=max_lifespan,
        x=x,
        y=y,
        pc=init_pc,
    )
    env.add_occupant(1, x, y)
    res = None
    for t in range(ticks):
        res = interp.execute_organism_tick(
            org, env, rng, tick=t, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1
        )
    return org, env, res, rng


def _build_python_fixtures():
    fixtures = []

    # F0: NOOP budget wrap + basal
    env0, rng0 = _make_py_env(101, 10)
    fixtures.append(("F00_noop_budget_wrap", *_run_py_ticks(
        make_genome([Instruction(Opcode.NOOP, 0)] * 4), env0, rng0, 100, 100, 20, 1, 1, max_insns=5
    )))

    # F1: SENSE/MOVE/GATHER/METABOLIZE/HALT(0)
    env1, rng1 = _make_py_env(7, 2, energy_per_resource=4)
    env1.cell_at(2, 1).resources = 15
    fixtures.append(("F01_sense_move_gather_metab", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.SENSE, 2),
            Instruction(Opcode.MOVE, 4),
            Instruction(Opcode.GATHER, 4),
            Instruction(Opcode.METABOLIZE, 3),
            Instruction(Opcode.HALT, 0),
        ]),
        env1, rng1, 20, 40, 20, 1, 1,
    )))

    # F2: SENSE(0,1,3) + SKIP_IF(1,2) + WAIT(0)
    env2, rng2 = _make_py_env(15, 10)
    env2.add_occupant(99, 1, 1)
    fixtures.append(("F02_sense_skip_wait", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.SENSE, 0),
            Instruction(Opcode.SKIP_IF, 1),
            Instruction(Opcode.NOOP, 0),
            Instruction(Opcode.SENSE, 1),
            Instruction(Opcode.SKIP_IF, 2),
            Instruction(Opcode.NOOP, 0),
            Instruction(Opcode.SENSE, 3),
            Instruction(Opcode.WAIT, 0),
        ]),
        env2, rng2, 35, 50, 20, 1, 1,
    )))

    # F3: Toroidal MOVE
    env3, rng3 = _make_py_env(22, 5, toroidal=True)
    fixtures.append(("F03_toroidal_move_wrap", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.MOVE, 3),
            Instruction(Opcode.MOVE, 0),
            Instruction(Opcode.MOVE, 1),
            Instruction(Opcode.HALT, 0),
        ]),
        env3, rng3, 20, 40, 10, 0, 0,
    )))

    # F4: Cargo & energy cap clamping
    env4, rng4 = _make_py_env(1, 20, max_gather_per_op=6, max_cargo_resources=5, energy_per_resource=4)
    fixtures.append(("F04_cargo_and_energy_caps", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.GATHER, 16),
            Instruction(Opcode.GATHER, 16),
            Instruction(Opcode.METABOLIZE, 0),
            Instruction(Opcode.HALT, 0),
        ]),
        env4, rng4, 15, 20, 10, 0, 0,
    )))

    # F5: Combined genome incl. MUTATE(0) + REPRODUCE(0) (low energy -> no spawn) across 2 ticks
    env5, rng5 = _make_py_env(20261215, 6)
    fixtures.append(("F05_combined_mutate_repro_2t", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.MUTATE, 0),
            Instruction(Opcode.SENSE, 0),
            Instruction(Opcode.GATHER, 0),
            Instruction(Opcode.METABOLIZE, 0),
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.WAIT, 0),
        ]),
        env5, rng5, 20, 60, 20, 1, 1, ticks=2, repro_thresh=40,
    )))

    # F6: Permanent HALT(1) across 2 ticks
    env6, rng6 = _make_py_env(42, 10)
    fixtures.append(("F06_perm_halt_2ticks", *_run_py_ticks(
        make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.HALT, 1), Instruction(Opcode.MOVE, 0)]),
        env6, rng6, 10, 40, 10, 0, 0, ticks=2,
    )))

    # F7: PC >= len normalization & SKIP_IF wrap
    env7, rng7 = _make_py_env(5, 10)
    fixtures.append(("F07_pc_oob_wrap_skip", *_run_py_ticks(
        make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.NOOP, 0), Instruction(Opcode.SKIP_IF, 0)]),
        env7, rng7, 20, 40, 10, 0, 0, max_insns=3, basal=0, init_pc=5,
    )))

    # F8: Basal starvation at tick 7 (direct single call at tick=7)
    env8, rng8 = _make_py_env(9, 10)
    interp8 = Interpreter(InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1), ReproductionConfig())
    org8 = Organism(1, None, make_genome([Instruction(Opcode.WAIT, 0)]), 1, 20, 10, 0, 0)
    env8.add_occupant(1, 0, 0)
    res8 = interp8.execute_organism_tick(org8, env8, rng8, tick=7, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    fixtures.append(("F08_basal_starvation", org8, env8, res8, rng8))

    # F9: Decode energy rejection at tick 4
    env9, rng9 = _make_py_env(9, 10)
    interp9 = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=asymmetric_experimental_execution_profile(25),
    )
    org9 = Organism(1, None, make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.MOVE, 0)]), 3, 20, 10, 1, 1)
    env9.add_occupant(1, 1, 1)
    res9 = interp9.execute_organism_tick(org9, env9, rng9, tick=4, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    fixtures.append(("F09_decode_energy_reject", org9, env9, res9, rng9))

    # F10: Post-op zero energy death at tick 2
    env10, rng10 = _make_py_env(9, 10)
    interp10 = Interpreter(InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1), ReproductionConfig())
    org10 = Organism(1, None, make_genome([Instruction(Opcode.MOVE, 1), Instruction(Opcode.WAIT, 0)]), 3, 20, 10, 1, 1)
    env10.add_occupant(1, 1, 1)
    res10 = interp10.execute_organism_tick(org10, env10, rng10, tick=2, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    fixtures.append(("F10_post_op_zero_energy", org10, env10, res10, rng10))

    # F11: Asymmetric execution budget throttle
    env11, rng11 = _make_py_env(1, 10)
    fixtures.append(("F11_asym_budget_throttle", *_run_py_ticks(
        make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.GATHER, 1), Instruction(Opcode.MOVE, 1)]),
        env11, rng11, 20, 40, 40, 0, 0,
        exec_profile=asymmetric_experimental_execution_profile(8),
    )))

    # F12: Uniform capped execution budget throttle
    env12, rng12 = _make_py_env(1, 10)
    fixtures.append(("F12_uniform_capped_throttle", *_run_py_ticks(
        make_genome([
            Instruction(Opcode.NOOP, 0), Instruction(Opcode.GATHER, 1), Instruction(Opcode.METABOLIZE, 1),
            Instruction(Opcode.SENSE, 0), Instruction(Opcode.MOVE, 1), Instruction(Opcode.HALT, 0),
        ]),
        env12, rng12, 30, 50, 40, 0, 0,
        exec_profile=uniform_capped_execution_profile(4, 18),
    )))

    # F13: Zero energy on WAIT with basal=0 at tick 1
    env13, rng13 = _make_py_env(3, 10)
    interp13 = Interpreter(InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=0), ReproductionConfig())
    org13 = Organism(1, None, make_genome([Instruction(Opcode.WAIT, 0), Instruction(Opcode.NOOP, 0)]), 0, 20, 10, 0, 0)
    env13.add_occupant(1, 0, 0)
    res13 = interp13.execute_organism_tick(org13, env13, rng13, tick=1, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    fixtures.append(("F13_zero_energy_wait", org13, env13, res13, rng13))

    # F14: Lifespan death over 3 ticks
    env14, rng14 = _make_py_env(3, 10)
    fixtures.append(("F14_lifespan_death_3t", *_run_py_ticks(
        make_genome([Instruction(Opcode.WAIT, 0)]),
        env14, rng14, 50, 50, 3, 0, 0, ticks=3,
    )))

    # F15: Multi-tick default forager crossing SKIP_IF(3) threshold across 4 ticks (repro age gate keeps M2.1.2 scope isolated)
    env15, rng15 = _make_py_env(20261215, 2, energy_per_resource=5)
    env15.cell_at(2, 1).resources = 10
    env15.cell_at(2, 2).resources = 18
    fixtures.append(("F15_forager_4ticks", *_run_py_ticks(
        default_forager_genome(), env15, rng15, 15, 60, 20, 1, 1, ticks=4, repro_thresh=30, min_repro_age=99,
    )))

    return fixtures


def main() -> int:
    elf_path = C_ROOT / "build" / "test_interp.elf"
    if not elf_path.exists():
        print(f"FAIL: ELF not found at {elf_path}")
        return 1

    rig = BaochipRig()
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

    base = rig.sym("g_pal_interp_report")
    total_size = REP_HEAD_SIZE + 16 * SNAP_SIZE
    raw = bytes(rig.mu.mem_read(base, total_size))

    head = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    magic, tests_run, tests_passed, tests_failed, first_fail_line = head[0:5]
    struct_sizes = list(head[5:8])
    err_codes = head[8:13]

    assert magic == 0x50414C34, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed (first line {first_fail_line})"
    assert err_codes == (3, 4, 9, 5, 8), f"Unexpected error codes: {err_codes}"

    py_fixtures = _build_python_fixtures()
    assert len(py_fixtures) == 16

    for idx, (label, org, env, res, rng) in enumerate(py_fixtures):
        off = REP_HEAD_SIZE + idx * SNAP_SIZE
        u = struct.unpack(SNAP_FMT, raw[off : off + SNAP_SIZE])
        c_e, c_sr, c_rs, c_env_tot = u[0:4]
        c_age, c_dtick, c_ecnt, c_vtot, c_mcnt, c_tvcost, c_att, c_exe, c_blk, c_rej = u[4:14]
        c_consumed, c_rng_s, c_rng_i = u[14:17]
        c_gx, c_gy, c_pc, c_glen = u[17:21]
        c_alive, c_halt, c_dcause, c_throt = u[21:25]
        c_ops = list(u[25:41])[:c_glen]
        c_opnds = list(u[41:57])[:c_glen]
        c_insn_cnts = list(u[57:67])
        c_throt_cnts = list(u[67:77])
        c_rej_cnts = list(u[77:87])
        c_cells = list(u[87:103])

        assert c_e == org.energy, f"{label} energy C={c_e} Py={org.energy}"
        assert c_sr == org.stored_resources, f"{label} cargo C={c_sr} Py={org.stored_resources}"
        assert c_rs == org.r_sense, f"{label} r_sense C={c_rs} Py={org.r_sense}"
        assert c_env_tot == env.total_resources(), f"{label} env_tot C={c_env_tot} Py={env.total_resources()}"
        assert c_age == org.age, f"{label} age C={c_age} Py={org.age}"
        assert c_dtick == (org.death_tick or 0), f"{label} death_tick C={c_dtick} Py={org.death_tick}"
        assert c_ecnt == org.execution_count, f"{label} exec_cnt C={c_ecnt} Py={org.execution_count}"
        assert c_vtot == org.virtual_cost_total, f"{label} vtot C={c_vtot} Py={org.virtual_cost_total}"
        assert c_mcnt == len(org.mutation_history), f"{label} mut_cnt C={c_mcnt} Py={len(org.mutation_history)}"
        assert c_tvcost == res.virtual_cost, f"{label} tvcost C={c_tvcost} Py={res.virtual_cost}"
        assert c_att == res.instructions_attempted, f"{label} att C={c_att} Py={res.instructions_attempted}"
        assert c_exe == res.instructions_executed, f"{label} exe C={c_exe} Py={res.instructions_executed}"
        assert c_blk == res.instructions_blocked_by_budget, f"{label} blk"
        assert c_rej == res.instructions_rejected_by_energy, f"{label} rej"
        assert c_consumed == env.total_resources_consumed, f"{label} consumed"
        assert (c_rng_s, c_rng_i) == (rng.state, rng.inc), f"{label} rng mismatch"
        assert (c_gx, c_gy) == (org.x, org.y), f"{label} pos C=({c_gx},{c_gy}) Py=({org.x},{org.y})"
        assert c_pc == org.pc, f"{label} pc C={c_pc} Py={org.pc}"
        assert c_glen == len(org.genome), f"{label} glen"
        assert c_alive == (1 if org.alive else 0), f"{label} alive"
        assert c_halt == (1 if org.permanently_halted else 0), f"{label} halt"
        assert c_dcause == DEATH_CAUSE_TO_INT[org.death_cause], f"{label} dcause"
        assert c_throt == (1 if res.throttled_by_execution_budget else 0), f"{label} throt_flag"
        assert list(zip(c_ops, c_opnds)) == [(int(i.opcode), i.operand) for i in org.genome], f"{label} genome"

        py_insn_cnts = [res.instruction_counts.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
        py_throt_cnts = [res.throttled_instruction_counts.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
        py_rej_cnts = [res.energy_rejected_instruction_counts.get(INSTRUCTION_SPECS[op].name, 0) for op in OP_BY_IDX]
        assert c_insn_cnts == py_insn_cnts, f"{label} insn_counts C={c_insn_cnts} Py={py_insn_cnts}"
        assert c_throt_cnts == py_throt_cnts, f"{label} throt_counts"
        assert c_rej_cnts == py_rej_cnts, f"{label} rej_counts"

        py_cells = [env.cell_at(x, y).resources for y in range(4) for x in range(4)]
        assert c_cells == py_cells, f"{label} cells"

        print(
            f"[MATCH] {label:28s}: e={c_e:3d}, cargo={c_sr:2d}, pos=({c_gx},{c_gy}), "
            f"pc={c_pc}, exe={c_exe:2d}, vc={c_tvcost:2d}, alive={c_alive}, rng=0x{c_rng_s:016X}"
        )

    print(f"C Interpreter Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    print("Interpreter Struct Sizes (RV32 / ILP32):")
    for nm, sz in zip(["pal_exec_cost_profile_t", "pal_interp_config_t", "pal_exec_result_t"], struct_sizes):
        print(f"  sizeof({nm}) = {sz} B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
