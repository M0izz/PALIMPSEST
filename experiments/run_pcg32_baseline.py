"""Run separate PAL_PRNG_PCG32_V1 baseline ecology benchmark with M1.1 parameters (seed=20261215).

Explicitly separated from historical MT19937 run_baseline.py; writes experiments/reports/pcg32_baseline_report.md.
"""

from __future__ import annotations

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
if str(SRC) not in sys.path:
    sys.path.insert(0, str(SRC))
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from palimpsest import (  # noqa: E402
    PRNG_PCG32_V1,
    SOFTWARE_REFERENCE,
    EnvironmentConfig,
    InterpreterConfig,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    default_forager_genome,
)
from experiments.run_baseline import exploratory_mutator_genome  # noqa: E402


def main() -> None:
    cfg = SimulationConfig(
        seed=20261215,
        ticks=120,
        initial_population=16,
        initial_energy=24,
        max_energy=64,
        max_lifespan=60,
        stop_on_extinction=True,
        hardware_profile=SOFTWARE_REFERENCE,
        prng_backend=PRNG_PCG32_V1,
        environment=EnvironmentConfig(
            width=10,
            height=10,
            initial_cell_resources=14,
            initial_resource_jitter=4,
            max_cell_resources=24,
            replenish_rate=2,
            cell_capacity=3,
            max_population=64,
            max_gather_per_op=6,
            max_cargo_resources=24,
            energy_per_resource=3,
        ),
        interpreter=InterpreterConfig(
            max_instructions_per_tick=16,
            basal_metabolic_cost=1,
            min_genome_length=1,
            max_genome_length=64,
        ),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=28,
            reproduction_energy_cost=14,
            offspring_initial_energy=14,
            min_reproduction_age=2,
            mutation_rate=0.06,
            min_genome_length=1,
            max_genome_length=64,
        ),
    )
    founders = [default_forager_genome(), exploratory_mutator_genome()]
    s = Simulation(cfg, founder_genomes=founders).run()
    last = s.tick_history[-1]

    report_path = ROOT / "experiments" / "reports" / "pcg32_baseline_report.md"
    report_path.write_text(
        "\n".join(
            [
                "# PALIMPSEST Baseline Ecology — PAL_PRNG_PCG32_V1 (seed=20261215)",
                "",
                "Separate baseline run using the shared cross-language **`PAL_PRNG_PCG32_V1`** PRNG backend "
                "(distinct random stream from historical `MT19937`).",
                "",
                "| Metric | Value |",
                "|---|---:|",
                f"| PRNG Backend | `{s.prng_backend}` |",
                f"| Seed | `{s.seed}` |",
                f"| Ticks Executed | `{s.ticks_executed}` |",
                f"| Final Population | `{s.final_population}` |",
                f"| Peak Population | `{s.peak_population}` |",
                f"| Total Births | `{s.total_births}` |",
                f"| Total Deaths | `{s.total_deaths}` |",
                f"| Total Mutations | `{s.total_mutations}` |",
                f"| Max Generation | `{s.max_generation_reached}` |",
                f"| Max Lineage Depth | `{s.max_lineage_depth}` |",
                f"| Cumulative Virtual Cost | `{s.cumulative_virtual_execution_cost}` |",
                f"| Final Shannon Diversity (bits) | `{last.shannon_diversity:.4f}` |",
                f"| Final Unique Genomes | `{last.unique_genomes}` |",
                f"| Measured Host Wall Time (ms) | `{s.total_measured_wall_time_ms:.2f}` |",
                "",
            ]
        ),
        encoding="utf-8",
    )
    print(
        f"pcg32_v1 seed={s.seed} ticks={s.ticks_executed} final_pop={s.final_population} "
        f"peak={s.peak_population} births={s.total_births} deaths={s.total_deaths} "
        f"mutations={s.total_mutations} max_gen={s.max_generation_reached} "
        f"vcost={s.cumulative_virtual_execution_cost} shannon={last.shannon_diversity:.4f}"
    )
    print(f"Wrote PCG32 baseline report to: {report_path}")


if __name__ == "__main__":
    main()
