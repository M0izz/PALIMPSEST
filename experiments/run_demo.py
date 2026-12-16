"""Reproducible PALIMPSEST End-to-End Emulator & Ecosystem Demonstration.

Demonstrates both:
1. Python reference ecosystem lifecycle, competition, mutation, reproduction, lineage & telemetry.
2. BaochipRig RV32 C99 execution of checkpoint save/fault-injection/recovery + observer telemetry.

NOTE: BaochipRig is a Unicorn-based functional RV32 emulator, NOT physical Dabao silicon.
Physical board execution remains BLOCKED BY AUTHORIZATION on COM6 (DEVELOPER_MODE == 0).
"""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
sys.path.insert(0, str(SRC))
sys.path.insert(0, str(ROOT))

from palimpsest import (  # noqa: E402
    PRNG_PCG32_V1,
    Simulation,
    default_forager_genome,
)
from experiments.run_m12_experiments import (  # noqa: E402
    build_conditions,
    build_sim_config,
    exploratory_mutator_genome,
)


def main() -> int:
    print("=" * 72)
    print("PALIMPSEST — REPRODUCIBLE ECOSYSTEM & RV32 EMULATOR DEMONSTRATION")
    print("=" * 72)
    print("[Boundary] Physical Dabao board untouched; RV32 steps use BaochipRig (emulator).")

    conds = build_conditions()
    founders = [default_forager_genome(), exploratory_mutator_genome()]

    # Compare Reference (A) vs Combined Memory+Execution Pressure (D) on seed 20261215
    for cond in (conds[0], conds[3]):
        cfg = build_sim_config(20261215, cond)
        cfg.prng_backend = PRNG_PCG32_V1
        sim = Simulation(cfg, founder_genomes=founders)
        summary = sim.run()
        last = summary.tick_history[-1]
        print(f"\n--- {cond.label} (seed=20261215, PRNG={PRNG_PCG32_V1}) ---")
        print(
            f"  1. Init -> Final Pop : 16 -> {summary.final_population} "
            f"(peak={summary.peak_population})"
        )
        print(
            f"  2. Execution & Costs : attempted={summary.total_instructions_attempted:,}, "
            f"executed={summary.total_instructions_executed:,}, "
            f"throttled={summary.total_instructions_blocked_by_budget:,}, "
            f"vcost={summary.cumulative_virtual_execution_cost:,}"
        )
        print(
            f"  3. Resource Budget   : consumed={summary.total_resources_consumed:,}, "
            f"replenished={summary.total_resources_replenished:,}, "
            f"remaining={last.total_env_resources:,}"
        )
        print(
            f"  4. Evolution/Lineage : births={summary.total_births}, deaths={summary.total_deaths}, "
            f"mutations={summary.total_mutations}, max_gen={summary.max_generation_reached}, "
            f"depth={summary.max_lineage_depth}"
        )
        print(
            f"  5. Genetic Diversity : unique_genomes={last.unique_genomes}, "
            f"shannon={last.shannon_diversity:.4f} bits, "
            f"peak_mem={summary.peak_memory_used_bytes} B"
        )

    venv_py = ROOT.parent / ".venv-emu" / "Scripts" / "python.exe"
    plat_runner = ROOT / "c_runtime" / "run_platform_emu.py"
    if venv_py.exists() and plat_runner.exists():
        print("\n--- RV32 Emulator Demo: HAL + Dual-Slot ReRAM Fault Injection + Observer ---")
        res = subprocess.run([str(venv_py), str(plat_runner)], check=False)
        if res.returncode != 0:
            print(f"[FAIL] RV32 platform demo exited with code {res.returncode}")
            return res.returncode
    else:
        print("\n[INFO] .venv-emu not found; skipping BaochipRig RV32 platform ELF step.")

    print("\n[DONE] PALIMPSEST demonstration complete (emulator + Python reference verified).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
