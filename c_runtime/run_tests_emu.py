"""Execute compiled M2.0.1 C99 foundation ELF in the M0.2 Baochip Unicorn emulator
and cross-verify PCG32 reference vectors against verify_pcg32.py.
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

from baochip_emu import BaochipRig  # noqa: E402
from palimpsest.prng import Pcg32Random  # noqa: E402

REPORT_FMT = "<5I8I32I32I32I32I8I8i16I2IIQQQ"
REPORT_SIZE = struct.calcsize(REPORT_FMT)


def _py_reference() -> dict[str, object]:
    r42 = Pcg32Random(42)
    s42 = [r42.next_u32() for _ in range(32)]
    r2026 = Pcg32Random(20261215)
    s2026 = [r2026.next_u32() for _ in range(32)]
    r0 = Pcg32Random(0)
    s0 = [r0.next_u32() for _ in range(32)]
    ru64 = Pcg32Random(0xFFFFFFFFFFFFFFFF)
    su64 = [ru64.next_u32() for _ in range(32)]

    r1001 = Pcg32Random(1001)
    below10 = [r1001.below(10) for _ in range(8)]
    range_m4_4 = [r1001.range_i32(-4, 4) for _ in range(8)]

    t60k = Pcg32Random.prob_thresh_from_ppm(60_000)

    r_rej = Pcg32Random(123456)
    reject_3e9 = [r_rej.below(3_000_000_000) for _ in range(16)]
    rej_state = r_rej.state
    rej_inc = r_rej.inc
    bern_60k = sum(1 for _ in range(1000) if r_rej.bernoulli_q32(t60k))
    return {
        "seed42": s42,
        "seed20261215": s2026,
        "seed0": s0,
        "seed_u64max": su64,
        "below10": below10,
        "range_m4_4": range_m4_4,
        "reject_3e9": reject_3e9,
        "reject_final_state": rej_state,
        "reject_final_inc": rej_inc,
        "thresh_60k": t60k,
        "bern_60k": bern_60k,
        "bern_1m": 32,
    }


def main() -> int:
    elf_path = C_ROOT / "build" / "test_foundation.elf"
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

    base = rig.sym("g_pal_test_report")
    raw = bytes(rig.mu.mem_read(base, REPORT_SIZE))
    unpacked = struct.unpack(REPORT_FMT, raw)

    magic, tests_run, tests_passed, tests_failed, first_fail_line = unpacked[0:5]
    struct_sizes = list(unpacked[5:13])
    c_seed42 = list(unpacked[13:45])
    c_seed2026 = list(unpacked[45:77])
    c_seed0 = list(unpacked[77:109])
    c_seedu64 = list(unpacked[109:141])
    c_below10 = list(unpacked[141:149])
    c_range_m4_4 = list(unpacked[149:157])
    c_reject_3e9 = list(unpacked[157:173])
    c_bern_hits = unpacked[173]
    c_bern_1m = unpacked[174]
    c_thresh_60k = unpacked[176]
    c_rej_state = unpacked[177]
    c_rej_inc = unpacked[178]

    assert magic == 0x50414C31, f"Bad magic: 0x{magic:08X}"
    assert tests_failed == 0, f"{tests_failed} C checks failed (first line {first_fail_line})"

    py_vecs = _py_reference()
    assert c_seed42 == py_vecs["seed42"], "seed42 32-word mismatch"
    assert c_seed2026 == py_vecs["seed20261215"], "seed20261215 32-word mismatch"
    assert c_seed0 == py_vecs["seed0"], "seed0 32-word mismatch"
    assert c_seedu64 == py_vecs["seed_u64max"], "seed_u64max 32-word mismatch"
    assert c_below10 == py_vecs["below10"], "below10 mismatch"
    assert c_range_m4_4 == py_vecs["range_m4_4"], "range(-4,4) mismatch"
    assert c_reject_3e9 == py_vecs["reject_3e9"], "rejection sampling 3e9 mismatch"
    assert c_rej_state == py_vecs["reject_final_state"], "rejection state mismatch"
    assert c_rej_inc == py_vecs["reject_final_inc"], "rejection inc mismatch"
    assert c_thresh_60k == py_vecs["thresh_60k"], "thresh 60000ppm mismatch"
    assert c_bern_hits == py_vecs["bern_60k"], "bern hits mismatch"
    assert c_bern_1m == py_vecs["bern_1m"], "bern 100pct hits mismatch"

    print(f"C Unit Tests: {tests_passed}/{tests_run} PASSED (0 failed)")
    print("Struct Sizes (RV32 / ILP32):")
    names = [
        "pal_instruction_t",
        "pal_genome_t",
        "pal_prng_t",
        "pal_slot_arena_t",
        "pal_bump_arena_t",
        "pal_mem_accountant_t",
        "pal_mem_snapshot_t",
        "pal_insn_spec_t",
    ]
    for nm, sz in zip(names, struct_sizes):
        print(f"  sizeof({nm}) = {sz} B")
    print(f"Rejection-sampling post-state match: state=0x{c_rej_state:016X}, inc=0x{c_rej_inc:016X}")
    print("PCG32 Cross-Language Verification (palimpsest.prng.Pcg32Random vs C99 RV32 ELF): 100% BIT-EXACT")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
