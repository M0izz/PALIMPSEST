"""Run Milestone 1.2 / 1.2.2 paired controlled substrate-pressure experiments (A, B, C, D, E).

Outputs:
- experiments/reports/m12_results.json (machine-readable per-seed, aggregate, and paired stats)
- experiments/reports/m12_report.md (human-readable comparison report)
"""

from __future__ import annotations

from collections import Counter
from dataclasses import dataclass
import json
from pathlib import Path
from statistics import mean, median, stdev
import sys
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
if str(SRC) not in sys.path:
    sys.path.insert(0, str(SRC))

from palimpsest import (  # noqa: E402
    SOFTWARE_REFERENCE,
    EnvironmentConfig,
    ExecutionCostProfile,
    Genome,
    Instruction,
    InterpreterConfig,
    MemoryBudgetConfig,
    Opcode,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    SimulationSummary,
    asymmetric_experimental_execution_profile,
    default_forager_genome,
    make_genome,
    uniform_capped_execution_profile,
    uniform_reference_execution_profile,
)

SEEDS: list[int] = [20261215] + list(range(1001, 1030))  # 30 matched seeds
DEFAULT_MEMORY_BUDGET_BYTES = 8192  # 8 KiB experimental partition within 2 MiB Dabao SRAM
DEFAULT_EXECUTION_BUDGET_PER_TICK = 18


def exploratory_mutator_genome() -> Genome:
    """Variant founder genome matching the M1.1 baseline experiment."""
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


@dataclass(frozen=True)
class ExperimentCondition:
    key: str
    label: str
    description: str
    memory_budget: MemoryBudgetConfig | None
    execution_profile: ExecutionCostProfile


def build_conditions() -> list[ExperimentCondition]:
    return [
        ExperimentCondition(
            key="A_SOFTWARE_REFERENCE",
            label="Experiment A: Software Reference (Control)",
            description="Unconstrained M1.1 baseline with uniform virtual costs and no modeled byte cap.",
            memory_budget=MemoryBudgetConfig(total_budget_bytes=None),
            execution_profile=uniform_reference_execution_profile(),
        ),
        ExperimentCondition(
            key="B_MEMORY_CONSTRAINED",
            label="Experiment B: Memory-Constrained (8192 B)",
            description=(
                "Explicit modeled 8192 B state budget (512 B runtime + 64 B/org + 4 B/inst + "
                "24 B/lineage node); uniform virtual costs."
            ),
            memory_budget=MemoryBudgetConfig(total_budget_bytes=DEFAULT_MEMORY_BUDGET_BYTES),
            execution_profile=uniform_reference_execution_profile(),
        ),
        ExperimentCondition(
            key="C_EXECUTION_CONSTRAINED",
            label="Experiment C: Asymmetric Execution Costs (Budget=18/tick)",
            description=(
                "Experimental asymmetric virtual execution costs with a 18-unit/tick per-organism "
                "budget; metabolic energy costs remain unchanged; memory unbounded."
            ),
            memory_budget=MemoryBudgetConfig(total_budget_bytes=None),
            execution_profile=asymmetric_experimental_execution_profile(
                virtual_budget_per_tick=DEFAULT_EXECUTION_BUDGET_PER_TICK
            ),
        ),
        ExperimentCondition(
            key="D_COMBINED_PRESSURE",
            label="Experiment D: Combined Pressure (8192 B + Budget=18/tick)",
            description="Combines the 8192 B memory budget and 18-unit asymmetric execution cap.",
            memory_budget=MemoryBudgetConfig(total_budget_bytes=DEFAULT_MEMORY_BUDGET_BYTES),
            execution_profile=asymmetric_experimental_execution_profile(
                virtual_budget_per_tick=DEFAULT_EXECUTION_BUDGET_PER_TICK
            ),
        ),
        ExperimentCondition(
            key="E_UNIFORM_CAPPED",
            label="Experiment E: Uniform Throughput Control (Cost=4/op, Budget=18/tick)",
            description=(
                "Uniform experimental virtual execution cost (4 units across all opcodes, matching "
                "the 4.0 unweighted mean of Condition C) under the same 18-unit/tick budget; "
                "metabolic energy costs and unbounded memory match A and C."
            ),
            memory_budget=MemoryBudgetConfig(total_budget_bytes=None),
            execution_profile=uniform_capped_execution_profile(
                uniform_op_cost=4,
                virtual_budget_per_tick=DEFAULT_EXECUTION_BUDGET_PER_TICK,
            ),
        ),
    ]


def build_sim_config(seed: int, cond: ExperimentCondition) -> SimulationConfig:
    """Return deterministic SimulationConfig matching run_baseline.py parameters."""
    return SimulationConfig(
        seed=seed,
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
        memory_budget=cond.memory_budget,
        execution_profile=cond.execution_profile,
    )


def summarize_run(seed: int, cond: ExperimentCondition, s: SimulationSummary) -> dict[str, Any]:
    last = s.tick_history[-1]
    success_rate = (
        s.total_births / s.total_reproduction_attempts
        if s.total_reproduction_attempts > 0
        else 0.0
    )
    return {
        "condition": cond.key,
        "seed": seed,
        "survived": s.extinct_at_tick is None and s.final_population > 0,
        "extinct_at_tick": s.extinct_at_tick,
        "ticks_executed": s.ticks_executed,
        "final_population": s.final_population,
        "peak_population": s.peak_population,
        "total_births": s.total_births,
        "total_deaths": s.total_deaths,
        "total_mutations": s.total_mutations,
        "total_reproduction_attempts": s.total_reproduction_attempts,
        "reproduction_success_rate": success_rate,
        "reproduction_failures_by_reason": dict(s.total_reproduction_failures_by_reason),
        "final_genome_length_min": last.genome_length_min,
        "final_genome_length_max": last.genome_length_max,
        "final_mean_genome_length": last.mean_genome_length,
        "final_genome_length_distribution": {
            str(k): v for k, v in last.genome_length_distribution.items()
        },
        "final_unique_genomes": last.unique_genomes,
        "final_genetic_diversity_ratio": last.genetic_diversity_ratio,
        "final_shannon_diversity": last.shannon_diversity,
        "max_generation_reached": s.max_generation_reached,
        "max_lineage_depth": s.max_lineage_depth,
        "memory_budget_bytes": s.memory_budget_bytes,
        "peak_memory_used_bytes": s.peak_memory_used_bytes,
        "final_memory_used_bytes": s.final_memory_used_bytes,
        "peak_memory_utilization": s.peak_memory_utilization,
        "total_memory_allocation_failures": s.total_memory_allocation_failures,
        "execution_budget_per_tick": s.execution_budget_per_tick,
        "mean_execution_budget_utilization": s.mean_execution_budget_utilization,
        "total_execution_budget_throttles": s.total_execution_budget_throttles,
        "total_instructions_attempted": s.total_instructions_attempted,
        "total_instructions_executed": s.total_instructions_executed,
        "total_instructions_blocked_by_budget": s.total_instructions_blocked_by_budget,
        "total_instructions_rejected_by_energy": s.total_instructions_rejected_by_energy,
        "throttled_instruction_counts": dict(s.cumulative_throttled_instruction_counts),
        "energy_rejected_instruction_counts": dict(s.cumulative_energy_rejected_instruction_counts),
        "cumulative_virtual_execution_cost": s.cumulative_virtual_execution_cost,
        "mean_virtual_cost_per_organism_tick": s.mean_virtual_cost_per_organism_tick,
        "mean_virtual_cost_per_organism_lifetime": s.mean_virtual_cost_per_organism_lifetime,
        "total_resources_consumed": s.total_resources_consumed,
        "total_resources_replenished": s.total_resources_replenished,
        "total_measured_wall_time_ms": s.total_measured_wall_time_ms,
    }


def dist_stats(values: list[float | int]) -> dict[str, float]:
    nums = [float(v) for v in values]
    return {
        "mean": mean(nums),
        "median": median(nums),
        "stdev": stdev(nums) if len(nums) > 1 else 0.0,
        "min": min(nums),
        "max": max(nums),
    }


def aggregate_condition(runs: list[dict[str, Any]]) -> dict[str, Any]:
    numeric_fields = [
        "final_population",
        "peak_population",
        "total_births",
        "total_deaths",
        "total_mutations",
        "total_reproduction_attempts",
        "reproduction_success_rate",
        "final_mean_genome_length",
        "final_genome_length_max",
        "final_unique_genomes",
        "final_genetic_diversity_ratio",
        "final_shannon_diversity",
        "max_generation_reached",
        "max_lineage_depth",
        "peak_memory_used_bytes",
        "final_memory_used_bytes",
        "total_memory_allocation_failures",
        "total_execution_budget_throttles",
        "total_instructions_attempted",
        "total_instructions_executed",
        "total_instructions_blocked_by_budget",
        "total_instructions_rejected_by_energy",
        "cumulative_virtual_execution_cost",
        "mean_virtual_cost_per_organism_tick",
        "mean_virtual_cost_per_organism_lifetime",
        "total_measured_wall_time_ms",
    ]
    agg: dict[str, Any] = {
        "n_seeds": len(runs),
        "survival_count": sum(1 for r in runs if r["survived"]),
        "extinction_count": sum(1 for r in runs if not r["survived"]),
        "survival_rate": sum(1 for r in runs if r["survived"]) / len(runs),
        "metrics": {f: dist_stats([r[f] for r in runs]) for f in numeric_fields},
    }

    mem_utils = [r["peak_memory_utilization"] for r in runs if r["peak_memory_utilization"] is not None]
    agg["metrics"]["peak_memory_utilization"] = dist_stats(mem_utils) if mem_utils else None

    exec_utils = [
        r["mean_execution_budget_utilization"]
        for r in runs
        if r["mean_execution_budget_utilization"] is not None
    ]
    agg["metrics"]["mean_execution_budget_utilization"] = dist_stats(exec_utils) if exec_utils else None

    reason_totals: Counter[str] = Counter()
    length_totals: Counter[str] = Counter()
    throttled_totals: Counter[str] = Counter()
    rejected_energy_totals: Counter[str] = Counter()
    for r in runs:
        reason_totals.update(r["reproduction_failures_by_reason"])
        length_totals.update(r["final_genome_length_distribution"])
        throttled_totals.update(r["throttled_instruction_counts"])
        rejected_energy_totals.update(r["energy_rejected_instruction_counts"])

    agg["reproduction_failure_reasons_total"] = dict(sorted(reason_totals.items()))
    agg["throttled_instruction_counts_total"] = dict(sorted(throttled_totals.items()))
    agg["energy_rejected_instruction_counts_total"] = dict(sorted(rejected_energy_totals.items()))
    agg["final_genome_length_pooled_distribution"] = {
        k: length_totals[k] for k in sorted(length_totals, key=int)
    }
    return agg


def paired_comparison(
    baseline_runs: list[dict[str, Any]],
    treatment_runs: list[dict[str, Any]],
) -> dict[str, Any]:
    fields = [
        "final_population",
        "peak_population",
        "total_births",
        "total_deaths",
        "total_mutations",
        "final_mean_genome_length",
        "final_shannon_diversity",
        "max_lineage_depth",
        "peak_memory_used_bytes",
        "cumulative_virtual_execution_cost",
        "mean_virtual_cost_per_organism_tick",
    ]
    base_by_seed = {r["seed"]: r for r in baseline_runs}
    treat_by_seed = {r["seed"]: r for r in treatment_runs}
    paired: dict[str, Any] = {}
    for f in fields:
        deltas = [treat_by_seed[s][f] - base_by_seed[s][f] for s in SEEDS]
        stats = dist_stats(deltas)
        stats["n_positive"] = sum(1 for d in deltas if d > 0)
        stats["n_negative"] = sum(1 for d in deltas if d < 0)
        stats["n_zero"] = sum(1 for d in deltas if d == 0)
        paired[f] = stats
    return paired


def build_provenance_manifest(conditions: list[ExperimentCondition]) -> dict[str, Any]:
    mem_cfg = MemoryBudgetConfig(total_budget_bytes=DEFAULT_MEMORY_BUDGET_BYTES)
    asym = asymmetric_experimental_execution_profile(DEFAULT_EXECUTION_BUDGET_PER_TICK)
    return {
        "memory_model": {
            "total_budget_bytes_constrained": {
                "value": DEFAULT_MEMORY_BUDGET_BYTES,
                "provenance": "EXPERIMENTAL",
                "note": "Controlled experimental SRAM partition within documented 2 MiB Dabao SRAM.",
            },
            "device_sram_reference_bytes": {
                "value": mem_cfg.device_sram_reference_bytes.value,
                "provenance": mem_cfg.device_sram_reference_bytes.provenance.value,
                "note": mem_cfg.device_sram_reference_bytes.notes,
            },
            "organism_struct_bytes": {
                "value": mem_cfg.organism_struct_bytes.value,
                "provenance": mem_cfg.organism_struct_bytes.provenance.value,
                "note": mem_cfg.organism_struct_bytes.notes,
            },
            "instruction_bytes": {
                "value": mem_cfg.instruction_bytes.value,
                "provenance": mem_cfg.instruction_bytes.provenance.value,
                "note": mem_cfg.instruction_bytes.notes,
            },
            "lineage_node_bytes": {
                "value": mem_cfg.lineage_node_bytes.value,
                "provenance": mem_cfg.lineage_node_bytes.provenance.value,
                "note": mem_cfg.lineage_node_bytes.notes,
            },
            "runtime_overhead_bytes": {
                "value": mem_cfg.runtime_overhead_bytes.value,
                "provenance": mem_cfg.runtime_overhead_bytes.provenance.value,
                "note": mem_cfg.runtime_overhead_bytes.notes,
            },
        },
        "execution_cost_profiles": {
            c.key: {
                "profile_name": c.execution_profile.name,
                "virtual_budget_per_tick": {
                    "value": c.execution_profile.virtual_budget_per_tick,
                    "provenance": (
                        "EXPERIMENTAL"
                        if c.execution_profile.virtual_budget_per_tick is not None
                        else "ASSUMED"
                    ),
                },
                "op_virtual_costs": {
                    op.name: {
                        "value": tp.value,
                        "provenance": tp.provenance.value,
                        "note": tp.notes,
                    }
                    for op, tp in c.execution_profile.op_virtual_costs.items()
                },
            }
            for c in conditions
            if c.key in ("A_SOFTWARE_REFERENCE", "C_EXECUTION_CONSTRAINED", "E_UNIFORM_CAPPED")
        },
        "host_wall_time_note": (
            "MEASURED on host Windows Python interpreter (time.perf_counter); "
            "explicitly separated from modeled virtual execution costs and not claimed as Dabao hardware timing."
        ),
        "asymmetric_profile_note": asym.provenance_note,
    }


def format_report(payload: dict[str, Any]) -> str:
    aggs = payload["aggregates"]
    paired = payload["paired_vs_A"]
    paired_ce = payload["paired_C_minus_E"]
    runs_by_cond = payload["runs"]
    lines: list[str] = []

    lines.append("# PALIMPSEST Milestone 1.2 / 1.2.2 — Controlled Substrate-Pressure Report\n")
    lines.append(
        "Paired comparison across 30 matched random seeds (`[20261215, 1001..1029]`, 120 ticks each, "
        "identical initial founder genomes and environment configuration).\n"
    )
    lines.append(
        "> **Provenance Notice**: Modeled memory byte sizes (`ASSUMED`) and asymmetric / capped virtual execution "
        "costs (`EXPERIMENTAL`) are controlled simulation parameters, **not** physical Baochip/Dabao hardware "
        "measurements. The documented Dabao SRAM size (`2,097,152 B`) is used strictly as an upper bound.\n"
    )

    lines.append("## 1. Experimental Conditions\n")
    for cond in payload["conditions"]:
        lines.append(f"- **{cond['key']}**: {cond['description']}")
    lines.append("")

    lines.append("## 2. Aggregate Summary Across 30 Matched Seeds\n")
    lines.append(
        "| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform Exec (4/op, 18/tick) |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|")

    cond_keys = [c["key"] for c in payload["conditions"]]

    def _fmt(cond_key: str, metric: str, decimals: int = 2) -> str:
        m = aggs[cond_key]["metrics"].get(metric)
        if m is None:
            return "n/a"
        return f"{m['mean']:.{decimals}f} +- {m['stdev']:.{decimals}f}"

    lines.append(
        "| Survival rate | "
        + " | ".join(f"{aggs[k]['survival_count']}/{aggs[k]['n_seeds']} ({aggs[k]['survival_rate']*100:.0f}%)" for k in cond_keys)
        + " |"
    )
    rows = [
        ("Final population", "final_population", 2),
        ("Peak population", "peak_population", 2),
        ("Total births", "total_births", 2),
        ("Total deaths", "total_deaths", 2),
        ("Total mutations", "total_mutations", 2),
        ("Repro success rate", "reproduction_success_rate", 4),
        ("Final mean genome length", "final_mean_genome_length", 2),
        ("Final max genome length", "final_genome_length_max", 2),
        ("Final unique genomes", "final_unique_genomes", 2),
        ("Final Shannon entropy (bits)", "final_shannon_diversity", 3),
        ("Max lineage depth", "max_lineage_depth", 2),
        ("Peak memory used (bytes)", "peak_memory_used_bytes", 1),
        ("Peak memory utilization", "peak_memory_utilization", 3),
        ("Memory allocation failures", "total_memory_allocation_failures", 1),
        ("Exec budget utilization", "mean_execution_budget_utilization", 3),
        ("Exec budget throttles", "total_execution_budget_throttles", 1),
        ("Instructions attempted", "total_instructions_attempted", 1),
        ("Instructions executed", "total_instructions_executed", 1),
        ("Blocked by exec budget", "total_instructions_blocked_by_budget", 1),
        ("Rejected by energy", "total_instructions_rejected_by_energy", 1),
        ("Virtual cost / organism-tick", "mean_virtual_cost_per_organism_tick", 2),
        ("Cumulative virtual cost", "cumulative_virtual_execution_cost", 1),
        ("Measured host time (ms)", "total_measured_wall_time_ms", 2),
    ]
    for label, key, dec in rows:
        lines.append(f"| {label} | " + " | ".join(_fmt(c, key, dec) for c in cond_keys) + " |")
    lines.append("")

    lines.append("## 3. Baseline Seed `20261215` Direct Comparison\n")
    lines.append(
        "| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform Exec (4/op, 18/tick) |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|")
    s2026 = {k: next(r for r in runs_by_cond[k] if r["seed"] == 20261215) for k in cond_keys}
    seed_rows = [
        ("Final population", "final_population", "d"),
        ("Peak population", "peak_population", "d"),
        ("Total births", "total_births", "d"),
        ("Total deaths", "total_deaths", "d"),
        ("Total mutations", "total_mutations", "d"),
        ("Final mean genome length", "final_mean_genome_length", ".2f"),
        ("Final Shannon entropy", "final_shannon_diversity", ".3f"),
        ("Max lineage depth", "max_lineage_depth", "d"),
        ("Peak memory (bytes)", "peak_memory_used_bytes", "d"),
        ("Memory alloc failures", "total_memory_allocation_failures", "d"),
        ("Exec throttles", "total_execution_budget_throttles", "d"),
        ("Insns attempted", "total_instructions_attempted", "d"),
        ("Insns executed", "total_instructions_executed", "d"),
        ("Blocked by budget", "total_instructions_blocked_by_budget", "d"),
        ("Rejected by energy", "total_instructions_rejected_by_energy", "d"),
        ("Cumulative virtual cost", "cumulative_virtual_execution_cost", "d"),
    ]
    for label, key, fmt_spec in seed_rows:
        vals = [format(s2026[k][key], fmt_spec) for k in cond_keys]
        lines.append(f"| {label} | " + " | ".join(vals) + " |")
    lines.append("")

    lines.append("## 4. Paired Differences (`vs A` and `C - E` Isolation)\n")
    lines.append(
        "| Metric | B - A | C - A | D - A | E - A (Throughput Cap) | C - E (Asymmetric Weight) |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|")
    paired_rows = [
        ("Final population", "final_population", 2),
        ("Total births", "total_births", 2),
        ("Final mean genome length", "final_mean_genome_length", 2),
        ("Final Shannon entropy", "final_shannon_diversity", 3),
        ("Max lineage depth", "max_lineage_depth", 2),
        ("Peak memory (bytes)", "peak_memory_used_bytes", 1),
        ("Virtual cost / org-tick", "mean_virtual_cost_per_organism_tick", 2),
    ]
    treat_keys = [
        "B_MEMORY_CONSTRAINED",
        "C_EXECUTION_CONSTRAINED",
        "D_COMBINED_PRESSURE",
        "E_UNIFORM_CAPPED",
    ]
    for label, key, dec in paired_rows:
        cells = []
        for tk in treat_keys:
            d = paired[tk][key]
            cells.append(f"{d['mean']:+.{dec}f} +- {d['stdev']:.{dec}f}")
        dce = paired_ce[key]
        cells.append(f"{dce['mean']:+.{dec}f} +- {dce['stdev']:.{dec}f}")
        lines.append(f"| {label} | " + " | ".join(cells) + " |")
    lines.append("")

    lines.append("## 5. Reproduction Failure & Throttled Opcode Breakdown (Pooled Across 30 Seeds)\n")
    all_reasons = sorted(
        {reason for k in cond_keys for reason in aggs[k]["reproduction_failure_reasons_total"]}
    )
    lines.append("| Reason | A | B | C | D | E |")
    lines.append("|---|---:|---:|---:|---:|---:|")
    for reason in all_reasons:
        lines.append(
            f"| `{reason}` | "
            + " | ".join(str(aggs[k]["reproduction_failure_reasons_total"].get(reason, 0)) for k in cond_keys)
            + " |"
        )
    lines.append("")

    all_throttled_ops = sorted(
        {op for k in cond_keys for op in aggs[k]["throttled_instruction_counts_total"]}
    )
    if all_throttled_ops:
        lines.append("### Throttled Opcodes Blocked by Execution Budget (Pooled Across 30 Seeds)\n")
        lines.append("| Opcode | A | B | C | D | E |")
        lines.append("|---|---:|---:|---:|---:|---:|")
        for op in all_throttled_ops:
            lines.append(
                f"| `{op}` | "
                + " | ".join(str(aggs[k]["throttled_instruction_counts_total"].get(op, 0)) for k in cond_keys)
                + " |"
            )
        lines.append("")
    return "\n".join(lines)


def main() -> None:
    conditions = build_conditions()
    founders = [default_forager_genome(), exploratory_mutator_genome()]

    all_runs: dict[str, list[dict[str, Any]]] = {}
    aggregates: dict[str, Any] = {}

    for cond in conditions:
        cond_runs: list[dict[str, Any]] = []
        for seed in SEEDS:
            cfg = build_sim_config(seed, cond)
            summary = Simulation(cfg, founder_genomes=founders).run()
            cond_runs.append(summarize_run(seed, cond, summary))
        all_runs[cond.key] = cond_runs
        aggregates[cond.key] = aggregate_condition(cond_runs)

    baseline_runs = all_runs["A_SOFTWARE_REFERENCE"]
    paired_vs_a = {
        cond.key: paired_comparison(baseline_runs, all_runs[cond.key])
        for cond in conditions
        if cond.key != "A_SOFTWARE_REFERENCE"
    }
    paired_c_minus_e = paired_comparison(
        all_runs["E_UNIFORM_CAPPED"],
        all_runs["C_EXECUTION_CONSTRAINED"],
    )

    payload = {
        "milestone": "M1.2.2",
        "seeds": SEEDS,
        "conditions": [
            {
                "key": c.key,
                "label": c.label,
                "description": c.description,
                "memory_budget_bytes": c.memory_budget.total_budget_bytes if c.memory_budget else None,
                "execution_budget_per_tick": c.execution_profile.virtual_budget_per_tick,
            }
            for c in conditions
        ],
        "provenance": build_provenance_manifest(conditions),
        "aggregates": aggregates,
        "paired_vs_A": paired_vs_a,
        "paired_C_minus_E": paired_c_minus_e,
        "runs": all_runs,
    }

    reports_dir = ROOT / "experiments" / "reports"
    reports_dir.mkdir(parents=True, exist_ok=True)
    json_path = reports_dir / "m12_results.json"
    md_path = reports_dir / "m12_report.md"

    json_path.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    md_path.write_text(format_report(payload), encoding="utf-8")
    print(f"Wrote JSON results to: {json_path}")
    print(f"Wrote Markdown report to: {md_path}")


if __name__ == "__main__":
    main()
