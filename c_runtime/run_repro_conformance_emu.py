"""Execute M2.1.3 reproduction ELF in BaochipRig and assert bit-exact Python/C parity."""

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
    Environment,
    EnvironmentConfig,
    MemoryAccountant,
    MemoryBudgetConfig,
    Organism,
    Pcg32Random,
    ReproductionConfig,
    attempt_reproduction,
    default_forager_genome,
)

REP_HEAD_FMT = "<5I4I3I"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 48 B
SNAP_FMT = "<4i10I2Q6H4B16B16b7I4x"
SNAP_SIZE = struct.calcsize(SNAP_FMT)  # 152 B

FAIL_REASON_IDX = {
    "dead": 0,
    "already_reproduced": 1,
    "low_energy": 2,
    "low_age": 3,
    "max_population": 4,
    "cell_full": 5,
    "memory_budget": 6,
}


def _make_harness(
    env_seed: int,
    toroidal: bool = False,
    cell_cap: int = 3,
    max_pop: int = 8,
    mem_budget: int | None = None,
):
    erng = Pcg32Random(env_seed)
    ecfg = EnvironmentConfig(
        width=4,
        height=4,
        initial_cell_resources=10,
        initial_resource_jitter=0,
        max_cell_resources=20,
        replenish_rate=0,
        cell_capacity=cell_cap,
        max_population=max_pop,
        toroidal=toroidal,
    )
    env = Environment(ecfg, erng)
    acct = MemoryAccountant(MemoryBudgetConfig(total_budget_bytes=mem_budget))
    orgs: list[Organism] = []
    next_id = [1]
    peak_mem = [0]
    fail_counts = {k: 0 for k in FAIL_REASON_IDX}

    def alloc_id() -> int:
        oid = next_id[0]
        next_id[0] += 1
        return oid

    def spawn_org(energy: int, max_energy: int, age: int, x: int, y: int) -> Organism:
        oid = alloc_id()
        o = Organism(
            organism_id=oid,
            parent_id=None,
            genome=default_forager_genome(),
            energy=energy,
            max_energy=max_energy,
            max_lifespan=60,
            x=x,
            y=y,
            age=age,
        )
        env.add_occupant(oid, x, y)
        orgs.append(o)
        return o

    def mem_check(child_len: int) -> bool:
        return acct.can_allocate_child([len(o.genome) for o in orgs if o.alive], len(orgs), child_len)

    def on_mem_fail() -> None:
        acct.record_failure()

    def on_mem_alloc(child_len: int) -> None:
        snap = acct.snapshot([len(o.genome) for o in orgs if o.alive] + [child_len], len(orgs) + 1)
        if snap.total_used_bytes > peak_mem[0]:
            peak_mem[0] = snap.total_used_bytes

    return env, acct, orgs, next_id, peak_mem, fail_counts, alloc_id, spawn_org, mem_check, on_mem_fail, on_mem_alloc


def _build_python_fixtures():
    fixtures = []
    base_rcfg = ReproductionConfig(
        reproduction_energy_threshold=28,
        reproduction_energy_cost=14,
        offspring_initial_energy=14,
        min_reproduction_age=2,
        mutation_rate=0.0,
    )

    # R00: success same cell
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(
        101, False, 3, 8, 8192
    )
    p = spawn(30, 60, 4, 1, 1)
    rng = Pcg32Random(500)
    child = attempt_reproduction(
        p, env, rng, base_rcfg, alloc_id, 1, 10, False, mchk, mfail, malloc, fails
    )
    if child is not None:
        orgs.append(child)
    fixtures.append(("R00_success_same_cell", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R01: prefer_adjacent=1, N full -> E
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(
        102, False, 1, 8, None
    )
    p = spawn(35, 60, 4, 1, 1)
    spawn(20, 60, 0, 1, 0)
    rng = Pcg32Random(501)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 2, 11, True, None, None, malloc, fails)
    if child is not None:
        orgs.append(child)
    fixtures.append(("R01_prefer_adj_east", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R02: toroidal wrap at (0,0) prefer_adjacent=1 -> N wrap (0,3)
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(
        103, True, 1, 8, None
    )
    p = spawn(35, 60, 4, 0, 0)
    rng = Pcg32Random(502)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 1, 12, True, None, None, malloc, fails)
    if child is not None:
        orgs.append(child)
    fixtures.append(("R02_toroidal_wrap_N", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R03: dead gate
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(104, False, 3, 8, None)
    p = spawn(35, 60, 4, 1, 1)
    p.alive = False
    rng = Pcg32Random(503)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 1, 13, False, None, None, malloc, fails)
    fixtures.append(("R03_gate_dead", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R04: already reproduced
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(105, False, 3, 8, None)
    p = spawn(35, 60, 4, 1, 1)
    p.reproduced_this_tick = True
    rng = Pcg32Random(504)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 1, 14, False, None, None, malloc, fails)
    fixtures.append(("R04_gate_already_repro", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R05: low energy
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(106, False, 3, 8, None)
    p = spawn(27, 60, 4, 1, 1)
    rng = Pcg32Random(505)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 1, 15, False, None, None, malloc, fails)
    fixtures.append(("R05_gate_low_energy", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R06: low age
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(107, False, 3, 8, None)
    p = spawn(35, 60, 1, 1, 1)
    rng = Pcg32Random(506)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 1, 16, False, None, None, malloc, fails)
    fixtures.append(("R06_gate_low_age", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R07: max population
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(108, False, 3, 4, None)
    p = spawn(35, 60, 4, 1, 1)
    rng = Pcg32Random(507)
    child = attempt_reproduction(p, env, rng, base_rcfg, alloc_id, 4, 17, False, None, None, malloc, fails)
    fixtures.append(("R07_gate_max_pop", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R08: cell full (0 RNG draws)
    rcfg_50 = ReproductionConfig(28, 14, 14, 2, mutation_rate=0.5)
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(109, False, 1, 16, None)
    p = spawn(35, 60, 4, 0, 0)
    spawn(20, 60, 0, 1, 0)
    spawn(20, 60, 0, 0, 1)
    rng = Pcg32Random(508)
    child = attempt_reproduction(p, env, rng, rcfg_50, alloc_id, 3, 18, False, None, None, malloc, fails)
    fixtures.append(("R08_gate_cell_full", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    # R09: memory budget fail AFTER mutate_genome (50% rate -> advances RNG!)
    env, acct, orgs, next_id, peak, fails, alloc_id, spawn, mchk, mfail, malloc = _make_harness(110, False, 3, 8, 700)
    p = spawn(35, 60, 4, 1, 1)
    rng = Pcg32Random(20261215)
    child = attempt_reproduction(p, env, rng, rcfg_50, alloc_id, 1, 19, False, mchk, mfail, malloc, fails)
    fixtures.append(("R09_mem_fail_keeps_rng", p, child, env, rng, acct, next_id[0], peak[0], fails, len(orgs)))

    return fixtures


def main() -> int:
    elf_path = C_ROOT / "build" / "test_repro.elf"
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

    base = rig.sym("g_pal_repro_report")
    raw = bytes(rig.mu.mem_read(base, REP_HEAD_SIZE + 10 * SNAP_SIZE))
    head = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    magic, tests_run, tests_passed, tests_failed, first_fail_line = head[0:5]
    struct_sizes = list(head[5:9])
    err_codes = head[9:12]

    assert magic == 0x50414C35, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed at line {first_fail_line}"
    assert err_codes == (6, 6, 9), f"Unexpected err codes: {err_codes}"

    py_fixtures = _build_python_fixtures()
    assert len(py_fixtures) == 10

    for idx, (label, p, child, env, rng, acct, next_oid, peak_mem, fails, lin_cnt) in enumerate(py_fixtures):
        off = REP_HEAD_SIZE + idx * SNAP_SIZE
        u = struct.unpack(SNAP_FMT, raw[off : off + SNAP_SIZE])
        c_pe, c_ce, c_cid, c_noid = u[0:4]
        c_pa, c_pf, c_pcnt, c_pgen, c_cgen, c_cmut, c_lcnt, c_mfail, c_pmem, c_occ = u[4:14]
        c_rng_s, c_rng_i = u[14:16]
        c_px, c_py, c_cx, c_cy, c_cglen, c_cimut = u[16:22]
        c_sp, c_fl, c_rsn, c_rthis = u[22:26]
        c_ops = list(u[26:42])[:c_cglen]
        c_opnds = list(u[42:58])[:c_cglen]
        c_fcounts = list(u[58:65])

        assert c_pe == p.energy, f"{label} parent energy"
        assert c_noid == next_oid, f"{label} next_oid C={c_noid} Py={next_oid}"
        assert c_pa == p.reproduction_attempts, f"{label} attempts"
        assert c_pf == p.reproduction_failures, f"{label} failures"
        assert c_pcnt == p.reproduction_count, f"{label} repro_count"
        assert c_pgen == p.generation, f"{label} parent gen"
        assert c_lcnt == lin_cnt, f"{label} lineage_count"
        assert c_mfail == acct.allocation_failures, f"{label} mem_fails"
        assert c_pmem == peak_mem, f"{label} peak_mem"
        assert (c_rng_s, c_rng_i) == (rng.state, rng.inc), f"{label} rng mismatch"
        assert (c_px, c_py) == (p.x, p.y), f"{label} parent pos"
        assert c_rthis == (1 if p.reproduced_this_tick else 0), f"{label} reproduced_this_tick"

        py_fcounts = [fails[k] for k in FAIL_REASON_IDX]
        assert c_fcounts == py_fcounts, f"{label} fail_counts C={c_fcounts} Py={py_fcounts}"

        if child is not None:
            assert c_sp == 1 and c_fl == 0, f"{label} expected spawn"
            assert c_ce == child.energy, f"{label} child energy"
            assert c_cid == child.organism_id, f"{label} child id"
            assert (c_cx, c_cy) == (child.x, child.y), f"{label} child pos"
            assert c_cgen == child.generation, f"{label} child gen"
            assert c_cglen == len(child.genome), f"{label} child glen"
            assert c_cmut == len(child.mutation_history), f"{label} child mut_cnt"
            assert c_cimut == len(child.mutation_history), f"{label} child inherited_mut_cnt"
            assert list(zip(c_ops, c_opnds)) == [(int(i.opcode), i.operand) for i in child.genome]
            assert c_occ == len(env.cell_at(child.x, child.y).occupants)
        else:
            assert c_sp == 0 and c_fl == 1, f"{label} expected failure"
            py_rsn = [i for i, k in enumerate(FAIL_REASON_IDX) if fails[k] > 0][0]
            assert c_rsn == py_rsn, f"{label} fail_reason C={c_rsn} Py={py_rsn}"

        print(
            f"[MATCH] {label:24s}: sp={c_sp} rsn={c_rsn} pe={c_pe} cid={c_cid} "
            f"oid={c_noid} peak={c_pmem} rng=0x{c_rng_s:016X}"
        )

    print(f"C Reproduction Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    print("Reproduction Struct Sizes (RV32 / ILP32):")
    for nm, sz in zip(
        ["pal_repro_config_t", "pal_repro_hooks_t", "pal_repro_runtime_t", "pal_repro_result_t"],
        struct_sizes,
    ):
        print(f"  sizeof({nm}) = {sz} B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
