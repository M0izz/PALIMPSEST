"""Execute RV32 HAL, ReRAM Checkpoint Fault-Injection, Entropy & Observer test ELF in BaochipRig."""

from __future__ import annotations

from pathlib import Path
import struct
import sys

C_ROOT = Path(__file__).resolve().parent
PAL_ROOT = C_ROOT.parent
EMU_DIR = PAL_ROOT.parent / "dabao-sdk" / "tools" / "emu"
sys.path.insert(0, str(EMU_DIR))

from baochip_emu import BaochipRig  # noqa: E402

FMT = "<7I4x2Q"
SIZE = struct.calcsize(FMT)  # 48 B


def main() -> int:
    elf_path = C_ROOT / "build" / "test_platform.elf"
    if not elf_path.exists():
        print(f"FAIL: ELF not found at {elf_path}")
        return 1

    rig = BaochipRig()
    rig.max_insns = 200_000_000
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

    raw = bytes(rig.mu.mem_read(rig.sym("g_pal_plat_report"), SIZE))
    magic, run_n, pass_n, fail_n, fail_line, pbytes, ppages, u_rng, r_rng = struct.unpack(FMT, raw)
    assert magic == 0x504C5446, f"Bad magic 0x{magic:08X}"
    assert fail_n == 0 and pass_n == run_n, f"{fail_n} platform checks failed at line {fail_line}"
    assert u_rng == r_rng and u_rng != 0, f"Resumed RNG mismatch 0x{r_rng:X} != 0x{u_rng:X}"

    print(
        f"C Platform Tests: {pass_n}/{run_n} PASSED (0 failed); "
        f"checkpoint={pbytes} B ({ppages} 32B pages); "
        f"uninterrupted==resumed RNG=0x{r_rng:016X}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
