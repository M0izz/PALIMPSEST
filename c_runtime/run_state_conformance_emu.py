"""Execute compiled M2.1.0 runtime state RV32 ELF in M0.2 Baochip emulator
and assert bit-exact cross-language initialization conformance against Python (PAL_PRNG_PCG32_V1).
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
    PRNG_PCG32_V1,
    EnvironmentConfig,
    MemoryBudgetConfig,
    Simulation,
    SimulationConfig,
    default_forager_genome,
)
from experiments.run_baseline import exploratory_mutator_genome  # noqa: E402

ORG_FMT = "<6i2I4H2B16B16b2x"
ORG_SIZE = struct.calcsize(ORG_FMT)  # 68 B

# Header: 5I + 8I + 6I + 4I = 23 I -> 92 B (+4 B pad before 8-byte aligned fixture[0]? Let's check!)
# Fixture: 2H + 4I + 2Q + 100i + 16*68B = 4 + 16 + 4(pad)->wait! 2H+4I = 20 bytes -> 4B pad before 2Q?
# Better: compute exact offsets matching RV32 ILP32 rules!
FIX_HEAD_FMT = "<2H4I4x2Q100i"
FIX_HEAD_SIZE = struct.calcsize(FIX_HEAD_FMT)
FIX_SIZE = FIX_HEAD_SIZE + 16 * ORG_SIZE  # aligned to 8? FIX_HEAD_SIZE = 4+16+4+16+400 = 440; + 16*68=1088 -> 1528 (mult of 8!)
REP_HEAD_FMT = "<5I8I6I4I4x"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 23*4 + 4 = 96 B (mult of 8!)


def _build_python_fixtures() -> list[tuple[str, SimulationConfig, list]]:
    tmpls = [default_forager_genome(), exploratory_mutator_genome()]
    return [
        (
            "A_zero_jitter_1_founder",
            SimulationConfig(
                seed=101,
                initial_population=1,
                initial_energy=24,
                max_energy=60,
                prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(
                    width=4, height=4, initial_cell_resources=10,
                    initial_resource_jitter=0, max_cell_resources=20,
                    cell_capacity=3, max_population=8,
                ),
            ),
            [tmpls[0]],
        ),
        (
            "B_nonzero_jitter_16_founders",
            SimulationConfig(
                seed=20261215,
                ticks=120,
                initial_population=16,
                initial_energy=24,
                max_energy=64,
                max_lifespan=60,
                prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(
                    width=10, height=10, initial_cell_resources=14,
                    initial_resource_jitter=4, max_cell_resources=24,
                    cell_capacity=3, max_population=64,
                ),
            ),
            tmpls,
        ),
        (
            "C_constrained_3x2_cap1",
            SimulationConfig(
                seed=77,
                initial_population=6,
                initial_energy=18,
                max_energy=40,
                prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(
                    width=3, height=2, initial_cell_resources=8,
                    initial_resource_jitter=2, max_cell_resources=15,
                    cell_capacity=1, max_population=6,
                ),
            ),
            [tmpls[0]],
        ),
        (
            "D_tight_memory_budget_1250B",
            SimulationConfig(
                seed=303,
                initial_population=6,
                initial_energy=20,
                max_energy=50,
                prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(
                    width=4, height=4, initial_cell_resources=12,
                    initial_resource_jitter=3, max_cell_resources=24,
                    cell_capacity=2, max_population=10,
                ),
                memory_budget=MemoryBudgetConfig(total_budget_bytes=1250),
            ),
            [tmpls[0]],
        ),
    ]


def main() -> int:
    elf_path = C_ROOT / "build" / "test_runtime_state.elf"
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

    base = rig.sym("g_pal_state_report")
    total_size = REP_HEAD_SIZE + 4 * FIX_SIZE
    raw = bytes(rig.mu.mem_read(base, total_size))

    rep_head = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    magic, tests_run, tests_passed, tests_failed, first_fail_line = rep_head[0:5]
    struct_sizes = list(rep_head[5:13])
    org_offsets = list(rep_head[13:19])
    e1_status, e2_status, e2_failures = rep_head[19:22]

    assert magic == 0x50414C32, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed (first line {first_fail_line})"
    assert e1_status == 6 and e2_status == 7 and e2_failures == 1

    # Verify Python raises on invalid E1 and E2 as well
    try:
        Simulation(
            SimulationConfig(
                seed=9, initial_population=17, prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(width=4, height=4, cell_capacity=1, max_population=20),
            )
        )
        raise AssertionError("Expected Python E1 failure")
    except ValueError:
        pass

    try:
        Simulation(
            SimulationConfig(
                seed=9, initial_population=16, prng_backend=PRNG_PCG32_V1,
                environment=EnvironmentConfig(width=4, height=4, cell_capacity=2, max_population=32),
                memory_budget=MemoryBudgetConfig(total_budget_bytes=1000),
            )
        )
        raise AssertionError("Expected Python E2 failure")
    except ValueError:
        pass

    # Cross-verify fixtures A, B, C, D bit-for-bit
    py_fixtures = _build_python_fixtures()
    for idx, (label, cfg, founders) in enumerate(py_fixtures):
        sim = Simulation(cfg, founder_genomes=founders)
        off = REP_HEAD_SIZE + idx * FIX_SIZE
        f_head = struct.unpack(FIX_HEAD_FMT, raw[off : off + FIX_HEAD_SIZE])
        c_w, c_h, c_org_cnt, c_lin_cnt, c_peak_mem, c_fin_mem = f_head[0:6]
        c_rng_state, c_rng_inc = f_head[6:8]
        c_cells = list(f_head[8 : 8 + c_w * c_h])

        assert (c_w, c_h) == (sim.env.config.width, sim.env.config.height), f"{label} dims"
        assert c_org_cnt == len(sim.living) == cfg.initial_population, f"{label} org count"
        assert c_lin_cnt == len(sim.lineage.nodes) == cfg.initial_population, f"{label} lineage count"
        assert c_peak_mem == sim.peak_memory_used_bytes, f"{label} peak mem"
        assert c_fin_mem == sim.final_memory_used_bytes, f"{label} final mem"
        assert (c_rng_state, c_rng_inc) == (sim.rng.state, sim.rng.inc), f"{label} PRNG state mismatch"

        py_cells = [
            sim.env.cell_at(x, y).resources
            for y in range(sim.env.config.height)
            for x in range(sim.env.config.width)
        ]
        assert c_cells == py_cells, f"{label} cell resources mismatch"

        org_base = off + FIX_HEAD_SIZE
        for oi, py_org in enumerate(sim.living):
            ob = org_base + oi * ORG_SIZE
            o_u = struct.unpack(ORG_FMT, raw[ob : ob + ORG_SIZE])
            c_id, c_pid, c_fid, c_e, c_sr, c_rs = o_u[0:6]
            c_age, c_gen, c_gx, c_gy, c_pc, c_glen, c_alive, c_halt = o_u[6:14]
            c_ops = list(o_u[14 : 14 + c_glen])
            c_opnds = list(o_u[30 : 30 + c_glen])

            py_ln = sim.lineage.nodes[py_org.organism_id]
            assert c_id == py_org.organism_id
            assert c_pid == (py_org.parent_id or 0)
            assert c_fid == py_ln.founder_id
            assert c_e == py_org.energy
            assert c_sr == py_org.stored_resources
            assert c_rs == py_org.r_sense
            assert c_age == py_org.age
            assert c_gen == py_org.generation
            assert (c_gx, c_gy) == (py_org.x, py_org.y)
            assert c_pc == py_org.pc
            assert c_glen == len(py_org.genome)
            assert c_alive == (1 if py_org.alive else 0)
            assert c_halt == (1 if py_org.permanently_halted else 0)
            assert list(zip(c_ops, c_opnds)) == [
                (int(ins.opcode), ins.operand) for ins in py_org.genome
            ]

        print(
            f"[MATCH] {label:28s}: {c_w}x{c_h} cells, {c_org_cnt} founders, "
            f"mem={c_fin_mem} B, rng=0x{c_rng_state:016X}"
        )

    print(f"C Runtime State Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    s_names = [
        "pal_env_config_t",
        "pal_cell_t",
        "pal_environment_t",
        "pal_organism_t",
        "pal_lineage_node_t",
        "pal_lineage_tracker_t",
        "pal_sim_config_t",
        "pal_sim_t",
    ]
    print("Struct Sizes (RV32 / ILP32):")
    for nm, sz in zip(s_names, struct_sizes):
        print(f"  sizeof({nm}) = {sz} B")
    o_names = [
        "pal_organism_t.organism_id",
        "pal_organism_t.energy",
        "pal_organism_t.grid_x",
        "pal_organism_t.genome_slot",
        "pal_organism_t.alive",
        "pal_sim_t.lineage",
    ]
    print("Key Offsets (RV32 / ILP32):")
    for nm, off in zip(o_names, org_offsets):
        print(f"  offsetof({nm}) = {off} B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
