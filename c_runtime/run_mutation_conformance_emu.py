"""Execute compiled M2.1.1 mutation engine RV32 ELF in M0.2 Baochip emulator
and assert bit-exact cross-language mutation conformance against Python (PAL_PRNG_PCG32_V1).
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
    Instruction,
    Opcode,
    Pcg32Random,
    default_forager_genome,
    make_genome,
)
from palimpsest.mutation import apply_self_mutation, mutate_genome  # noqa: E402
from experiments.run_baseline import exploratory_mutator_genome  # noqa: E402


class InstrumentedPcg32(Pcg32Random):
    """Exact Pcg32Random wrapper counting raw next_u32() draws without altering stream."""

    def __init__(self, seed: int = 0) -> None:
        self.raw_draws = 0
        super().__init__(seed)

    def reset_draw_counter(self) -> None:
        self.raw_draws = 0

    def next_u32(self) -> int:
        self.raw_draws += 1
        return super().next_u32()


EV_FMT = "<IHH4BBbBb"
EV_SIZE = struct.calcsize(EV_FMT)  # 16 B
SNAP_HEAD_FMT = "<8H4B2H2Q64B64b"
SNAP_HEAD_SIZE = struct.calcsize(SNAP_HEAD_FMT)  # 168 B
SNAP_SIZE = SNAP_HEAD_SIZE + 66 * EV_SIZE  # 1224 B
REP_HEAD_FMT = "<5I4I4I4x"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 56 B

OP_TYPE_TO_INT = {"substitute": 0, "insert": 1, "delete": 2}
SOURCE_TO_INT = {"inherited": 0, "self_mutate": 1}


def _build_python_fixtures():
    g_forager = default_forager_genome()
    g_64 = make_genome([g_forager[i % len(g_forager)] for i in range(64)])
    g_min = make_genome([Instruction(Opcode.SENSE, 0)])
    g_noop1 = make_genome([Instruction(Opcode.NOOP, 0)])
    g_noop2 = make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.NOOP, 0)])
    g_wrap = make_genome([Instruction(Opcode.MOVE, 0), Instruction(Opcode.MOVE, 4)])
    g_exp = exploratory_mutator_genome()

    def _run_mutate(genome, seed, rate_ppm, tick=0, min_len=1, max_len=64, allow_indel=True, pre_draws=0, exp_buf_cap=66):
        rng = InstrumentedPcg32(seed)
        for _ in range(pre_draws):
            rng.next_u32()
        rng.reset_draw_counter()
        rate = rate_ppm / 1_000_000.0
        out_g, events = mutate_genome(
            genome, rng=rng, mutation_rate=rate, min_length=min_len, max_length=max_len,
            tick=tick, source="inherited", allow_indel=allow_indel,
        )
        return genome, out_g, events, rng, exp_buf_cap

    def _run_self(genome, seed, mode, pc=0, tick=0, pre_draws=0):
        rng = InstrumentedPcg32(seed)
        for _ in range(pre_draws):
            rng.next_u32()
        rng.reset_draw_counter()
        out_g, ev = apply_self_mutation(genome, rng=rng, mode=mode, pc=pc, tick=tick)
        return genome, out_g, [ev], rng, 66

    return [
        ("F01_rate_zero", *_run_mutate(g_forager, 42, 0, tick=4)),
        ("F02_sub_only", *_run_mutate(g_forager, 20261215, 500_000, tick=1, allow_indel=False)),
        ("F03_operand_tweak_wrap", *_run_self(g_wrap, 77, mode=1, pc=0, tick=5)),
        ("F04_insert_only", *_run_mutate(g_forager, 32, 150_000, tick=1)),
        ("F05_delete_only", *_run_mutate(g_forager, 47, 150_000, tick=1)),
        ("F06_multi_op_pass", *_run_mutate(g_forager, 20, 350_000, tick=2)),
        ("F07_fixed_op_fallback", *_run_self(g_noop2, 91, mode=1, pc=0, tick=6)),
        ("F08_retry_diff", *_run_self(g_forager, 181, mode=2, pc=1, tick=7)),
        ("F09a_min_len_blocked", *_run_mutate(g_min, 3, 200_000, tick=9)),
        ("F09b_min_len_ins_del", *_run_mutate(g_min, 11, 1_000_000, tick=9)),
        ("F10_max_len_blocked", *_run_mutate(g_64, 55, 250_000, tick=10)),
        ("F11_all_misses", *_run_mutate(g_forager, 3, 50_000, tick=3)),
        ("F12_same_twice_noop", *_run_self(g_noop1, 176, mode=0, pc=0, tick=12)),
        ("F15_event_buf_overflow", *_run_mutate(g_forager, 20, 350_000, tick=2, exp_buf_cap=2)),
        ("F16a_midstream_self", *_run_self(g_forager, 1001, mode=0, pc=0, tick=14, pre_draws=5)),
        ("F16b_exploratory_6pct", *_run_mutate(g_exp, 20261215, 60_000, tick=15)),
    ]


def main() -> int:
    elf_path = C_ROOT / "build" / "test_mutate.elf"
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

    base = rig.sym("g_pal_mut_report")
    total_size = REP_HEAD_SIZE + 16 * SNAP_SIZE
    raw = bytes(rig.mu.mem_read(base, total_size))

    head = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    magic, tests_run, tests_passed, tests_failed, first_fail_line = head[0:5]
    struct_sizes = list(head[5:9])
    inv_g_st, inv_cfg_st, inv_mode_st, _ = head[9:13]

    assert magic == 0x50414C33, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed (first line {first_fail_line})"
    assert inv_g_st == 2 and inv_cfg_st == 9 and inv_mode_st == 9

    py_fixtures = _build_python_fixtures()
    assert len(py_fixtures) == 16

    for idx, (label, in_g, out_g, events, rng, buf_cap) in enumerate(py_fixtures):
        off = REP_HEAD_SIZE + idx * SNAP_SIZE
        s_head = struct.unpack(SNAP_HEAD_FMT, raw[off : off + SNAP_HEAD_SIZE])
        (
            c_len,
            c_ev_emitted,
            c_ev_changed,
            c_sub,
            c_ins,
            c_del,
            c_retries,
            c_words,
            c_changed,
            c_ins_blk,
            c_del_blk,
            c_buf_ovf,
            c_buf_cnt,
            c_buf_drop,
            c_rng_state,
            c_rng_inc,
        ) = s_head[0:16]
        c_ops = list(s_head[16:80])[:c_len]
        c_opnds = list(s_head[80:144])[:c_len]

        assert c_len == len(out_g), f"{label}: len C={c_len} Py={len(out_g)}"
        assert list(zip(c_ops, c_opnds)) == [(int(i.opcode), i.operand) for i in out_g], f"{label}: genome mismatch"
        assert c_ev_emitted == len(events), f"{label}: events_emitted C={c_ev_emitted} Py={len(events)}"
        assert c_words == rng.raw_draws, f"{label}: rng_words C={c_words} Py={rng.raw_draws}"
        assert (c_rng_state, c_rng_inc) == (rng.state, rng.inc), f"{label}: rng state mismatch"
        assert c_changed == (1 if out_g != in_g else 0), f"{label}: genome_changed mismatch"

        expected_stored = min(len(events), buf_cap)
        assert c_buf_cnt == expected_stored, f"{label}: buf_count C={c_buf_cnt} exp={expected_stored}"
        assert c_buf_drop == max(0, len(events) - buf_cap), f"{label}: buf_dropped mismatch"
        assert c_buf_ovf == (1 if len(events) > buf_cap else 0), f"{label}: buf_overflowed mismatch"

        ev_base = off + SNAP_HEAD_SIZE
        for ei in range(expected_stored):
            ev_py = events[ei]
            eo = ev_base + ei * EV_SIZE
            c_tick, c_idx, c_seq, c_src, c_op_t, c_has_old, c_has_new, c_oo, c_oa, c_no, c_na = struct.unpack(
                EV_FMT, raw[eo : eo + EV_SIZE]
            )
            assert c_tick == ev_py.tick, f"{label} ev[{ei}] tick"
            assert c_idx == ev_py.index, f"{label} ev[{ei}] index"
            assert c_seq == ei, f"{label} ev[{ei}] sequence"
            assert c_src == SOURCE_TO_INT[ev_py.source], f"{label} ev[{ei}] source"
            assert c_op_t == OP_TYPE_TO_INT[ev_py.op_type], f"{label} ev[{ei}] op_type"
            assert c_has_old == (1 if ev_py.old_instruction is not None else 0), f"{label} ev[{ei}] has_old"
            assert c_has_new == (1 if ev_py.new_instruction is not None else 0), f"{label} ev[{ei}] has_new"
            if ev_py.old_instruction is not None:
                assert (c_oo, c_oa) == (int(ev_py.old_instruction.opcode), ev_py.old_instruction.operand)
            if ev_py.new_instruction is not None:
                assert (c_no, c_na) == (int(ev_py.new_instruction.opcode), ev_py.new_instruction.operand)

        print(
            f"[MATCH] {label:23s}: len={c_len:2d}, ev={c_ev_emitted:2d} "
            f"(stored={c_buf_cnt:2d}, drop={c_buf_drop}), retries={c_retries}, "
            f"draws={c_words:3d}, rng=0x{c_rng_state:016X}"
        )

    print(f"C Mutation Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    print("Mutation Struct Sizes (RV32 / ILP32):")
    for nm, sz in zip(
        ["pal_mutation_event_t", "pal_mutation_event_buf_t", "pal_mutate_config_t", "pal_mutate_result_t"],
        struct_sizes,
    ):
        print(f"  sizeof({nm}) = {sz} B")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
