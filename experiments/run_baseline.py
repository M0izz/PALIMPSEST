"""Run a deterministic Milestone 1.1 baseline ecology experiment and write a Markdown report."""

from __future__ import annotations

import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
if str(SRC) not in sys.path:
    sys.path.insert(0, str(SRC))

from palimpsest import (  # noqa: E402
    SOFTWARE_REFERENCE,
    EnvironmentConfig,
    Genome,
    Instruction,
    InterpreterConfig,
    Opcode,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    make_genome,
)


def exploratory_mutator_genome() -> Genome:
    """Variant founder genome that occasionally exercises MUTATE(1) on its own operands."""
    return make_genome(
        [
            Instruction(Opcode.SENSE, 2),
            Instruction(Opcode.MOVE, 4),
            Instruction(Opcode.GATHER, 0),
            Instruction(Opcode.METABOLIZE, 0),
            Instruction(Opcode.SKIP_IF, 3),
            Instruction(Opcode.HALT, 0),
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.MUTATE, 1),
            Instruction(Opcode.HALT, 0),
        ]
    )


def run_experiment() -> Path:
    cfg = SimulationConfig(
        seed=20261215,
        ticks=120,
        initial_population=16,
        initial_energy=24,
        max_energy=64,
        max_lifespan=60,
        stop_on_extinction=True,
        hardware_profile=SOFTWARE_REFERENCE,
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

    from palimpsest.genome import default_forager_genome

    founders = [default_forager_genome(), exploratory_mutator_genome()]
    sim = Simulation(cfg, founder_genomes=founders)
    summary = sim.run()

    # Verify exact repeatability with same seed
    summary_repeat = Simulation(cfg, founder_genomes=founders).run()
    assert summary.final_population == summary_repeat.final_population
    assert summary.total_births == summary_repeat.total_births
    assert summary.cumulative_virtual_execution_cost == summary_repeat.cumulative_virtual_execution_cost

    report_dir = ROOT / "experiments" / "reports"
    report_dir.mkdir(parents=True, exist_ok=True)
    report_path = report_dir / "baseline_report.md"

    sample_ticks = [0, 19, 39, 59, 79, 99, summary.ticks_executed - 1]
    seen = set()
    rows = []
    for t in sample_ticks:
        if 0 <= t < len(summary.tick_history) and t not in seen:
            seen.add(t)
            m = summary.tick_history[t]
            rows.append(
                f"| {m.tick} | {m.population} | {m.births} | {m.deaths} | "
                f"{m.mean_energy:.2f} | {m.median_energy:.2f} | {m.unique_genomes} | "
                f"{m.shannon_diversity:.3f} | {m.max_lineage_depth} | "
                f"{m.total_virtual_execution_cost} | {m.measured_wall_time_ms:.3f} |"
            )

    last_tick = summary.tick_history[-1] if summary.tick_history else None
    gen_rows = [
        f"| {g.generation} | {g.total_organisms} | {g.currently_living} | "
        f"{g.mean_lifespan_deceased:.2f} | {g.total_reproductions} | {g.total_mutations} |"
        for g in summary.generation_summaries
    ]
    insn_rows = [
        f"| `{name}` | {count} |"
        for name, count in sorted(summary.cumulative_instruction_counts.items())
    ]

    md = "\n".join(
        [
            "# PALIMPSEST Milestone 1.1 — Baseline Software Simulation Report",
            "",
            "> **Note:** This experiment ran exclusively in software (`SOFTWARE_REFERENCE` profile). "
            "Simulated virtual execution costs are abstract VM cost units, NOT Baochip-1x hardware cycles.",
            "",
            "## Configuration",
            "",
            f"- **Seed**: `{summary.seed}`",
            f"- **Hardware Profile**: `{summary.profile_name}`",
            f"- **Grid**: `{cfg.environment.width}x{cfg.environment.height}` (cell capacity `{cfg.environment.cell_capacity}`, max population `{cfg.environment.max_population}`)",
            f"- **Ticks Requested / Executed**: `{summary.ticks_requested}` / `{summary.ticks_executed}`",
            f"- **Initial Population**: `{cfg.initial_population}` (`8` baseline foragers + `8` exploratory mutators)",
            f"- **Mutation Rate**: `{cfg.reproduction.mutation_rate}` (substitution, insertion, deletion within `[{cfg.interpreter.min_genome_length}, {cfg.interpreter.max_genome_length}]`)",
            "",
            "## Aggregate Outcomes",
            "",
            f"- **Final Population**: `{summary.final_population}` (peak `{summary.peak_population}`, extinct tick: `{summary.extinct_at_tick}`)",
            f"- **Total Births / Deaths**: `{summary.total_births}` / `{summary.total_deaths}`",
            f"- **Total Mutations Recorded**: `{summary.total_mutations}`",
            f"- **Max Generation / Lineage Depth**: `{summary.max_generation_reached}` / `{summary.max_lineage_depth}`",
            f"- **Final Mean Lifespan (Deceased)**: `{last_tick.mean_lifespan_deceased:.2f}` ticks" if last_tick else "- **Final Mean Lifespan**: `0.00`",
            f"- **Final Genome Length Distribution**: `{last_tick.genome_length_distribution}`" if last_tick else "- **Final Genome Length Distribution**: `{}`",
            f"- **Cumulative Virtual Execution Cost**: `{summary.cumulative_virtual_execution_cost}` units",
            f"- **Resources Consumed / Replenished**: `{summary.total_resources_consumed}` / `{summary.total_resources_replenished}`",
            f"- **Measured Host Wall-Clock Time**: `{summary.total_measured_wall_time_ms:.2f}` ms",
            "",
            "## Sampled Timeline",
            "",
            "| Tick | Pop | Births | Deaths | Mean E | Median E | Unique Genomes | Shannon (bits) | Max Depth | Virtual Cost | Host Time (ms) |",
            "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
            *rows,
            "",
            "## Cohort Summary by Generation",
            "",
            "| Generation | Total Born | Living | Mean Deceased Lifespan | Reproductions | Mutations |",
            "| ---: | ---: | ---: | ---: | ---: | ---: |",
            *gen_rows,
            "",
            "## Cumulative Instruction Execution Counts",
            "",
            "| Instruction | Executions |",
            "| --- | ---: |",
            *insn_rows,
            "",
        ]
    )

    report_path.write_text(md, encoding="utf-8")
    print(f"Wrote baseline report to {report_path}")
    print(
        f"seed={summary.seed} ticks={summary.ticks_executed} final_pop={summary.final_population} "
        f"peak={summary.peak_population} births={summary.total_births} deaths={summary.total_deaths} "
        f"mutations={summary.total_mutations} max_gen={summary.max_generation_reached} "
        f"vcost={summary.cumulative_virtual_execution_cost} wall_ms={summary.total_measured_wall_time_ms:.2f}"
    )
    return report_path


if __name__ == "__main__":
    os.environ.setdefault("PYTHONUTF8", "1")
    run_experiment()
