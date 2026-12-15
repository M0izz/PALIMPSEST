"""Quantitative metrics separating virtual execution cost from measured host wall time."""

from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field
import math
from statistics import mean, median
from typing import Iterable

from .organism import Organism


@dataclass(frozen=True)
class TickMetrics:
    """Complete snapshot of ecological, genetic, and computational state at one tick."""

    tick: int
    population: int
    births: int
    deaths: int
    deaths_by_energy: int
    deaths_by_lifespan: int
    mean_energy: float
    median_energy: float
    genome_length_min: int
    genome_length_max: int
    mean_genome_length: float
    genome_length_distribution: dict[int, int]
    unique_genomes: int
    genetic_diversity_ratio: float
    shannon_diversity: float
    mean_lifespan_deceased: float
    mean_age_living: float
    max_generation_living: int
    max_lineage_depth: int
    instruction_counts: dict[str, int]
    total_virtual_execution_cost: int
    cumulative_virtual_execution_cost: int
    resources_consumed_tick: int
    resources_replenished_tick: int
    total_env_resources: int
    measured_wall_time_ms: float
    memory_used_bytes: int = 0
    peak_memory_used_bytes_tick: int = 0
    memory_budget_bytes: int | None = None
    memory_utilization: float | None = None
    memory_allocation_failures_cumulative: int = 0
    execution_budget_per_tick: int | None = None
    execution_budget_utilization: float | None = None
    execution_budget_throttles_tick: int = 0
    instructions_attempted_tick: int = 0
    instructions_executed_tick: int = 0
    instructions_blocked_by_budget_tick: int = 0
    instructions_rejected_by_energy_tick: int = 0
    throttled_instruction_counts_tick: dict[str, int] = field(default_factory=dict)
    energy_rejected_instruction_counts_tick: dict[str, int] = field(default_factory=dict)
    mean_virtual_cost_per_organism: float = 0.0
    reproduction_attempts_tick: int = 0
    reproduction_successes_tick: int = 0
    reproduction_failures_by_reason_tick: dict[str, int] = field(default_factory=dict)


@dataclass(frozen=True)
class GenerationSummary:
    """Aggregated cohort statistics grouped by generation number."""

    generation: int
    total_organisms: int
    currently_living: int
    mean_lifespan_deceased: float
    total_reproductions: int
    total_mutations: int


@dataclass
class SimulationSummary:
    """End-of-run metrics across all ticks and generations."""

    seed: int
    profile_name: str
    ticks_requested: int
    ticks_executed: int
    extinct_at_tick: int | None
    final_population: int
    total_births: int
    total_deaths: int
    total_mutations: int
    peak_population: int
    max_generation_reached: int
    max_lineage_depth: int
    cumulative_virtual_execution_cost: int
    prng_backend: str = "MT19937"
    cumulative_instruction_counts: dict[str, int] = field(default_factory=dict)
    total_resources_consumed: int = 0
    total_resources_replenished: int = 0
    total_measured_wall_time_ms: float = 0.0
    population_per_generation: dict[int, int] = field(default_factory=dict)
    generation_summaries: list[GenerationSummary] = field(default_factory=list)
    tick_history: list[TickMetrics] = field(default_factory=list)
    memory_budget_bytes: int | None = None
    peak_memory_used_bytes: int = 0
    final_memory_used_bytes: int = 0
    peak_memory_utilization: float | None = None
    total_memory_allocation_failures: int = 0
    execution_profile_name: str = "UNIFORM_REFERENCE"
    execution_budget_per_tick: int | None = None
    total_execution_budget_throttles: int = 0
    total_instructions_attempted: int = 0
    total_instructions_executed: int = 0
    total_instructions_blocked_by_budget: int = 0
    total_instructions_rejected_by_energy: int = 0
    cumulative_throttled_instruction_counts: dict[str, int] = field(default_factory=dict)
    cumulative_energy_rejected_instruction_counts: dict[str, int] = field(default_factory=dict)
    mean_execution_budget_utilization: float | None = None
    mean_virtual_cost_per_organism_tick: float = 0.0
    mean_virtual_cost_per_organism_lifetime: float = 0.0
    total_reproduction_attempts: int = 0
    total_reproduction_failures_by_reason: dict[str, int] = field(default_factory=dict)


def compute_shannon_diversity(signatures: Iterable[str]) -> tuple[int, float, float]:
    """Compute (unique_count, unique_ratio, shannon_entropy_bits) over genome signatures."""
    counts = Counter(signatures)
    total = sum(counts.values())
    if total == 0:
        return (0, 0.0, 0.0)
    unique_count = len(counts)
    ratio = unique_count / total
    entropy = 0.0
    for c in counts.values():
        p = c / total
        if p > 0:
            entropy -= p * math.log2(p)
    return (unique_count, ratio, entropy)


def compute_tick_metrics(
    tick: int,
    living: list[Organism],
    all_organisms: list[Organism],
    births: int,
    deaths_energy: int,
    deaths_lifespan: int,
    instruction_counts: dict[str, int],
    tick_virtual_cost: int,
    cumulative_virtual_cost: int,
    max_lineage_depth: int,
    resources_consumed_tick: int,
    resources_replenished_tick: int,
    total_env_resources: int,
    measured_wall_time_ms: float,
    memory_used_bytes: int = 0,
    peak_memory_used_bytes_tick: int = 0,
    memory_budget_bytes: int | None = None,
    memory_utilization: float | None = None,
    memory_allocation_failures_cumulative: int = 0,
    execution_budget_per_tick: int | None = None,
    execution_budget_utilization: float | None = None,
    execution_budget_throttles_tick: int = 0,
    instructions_attempted_tick: int = 0,
    instructions_executed_tick: int = 0,
    instructions_blocked_by_budget_tick: int = 0,
    instructions_rejected_by_energy_tick: int = 0,
    throttled_instruction_counts_tick: dict[str, int] | None = None,
    energy_rejected_instruction_counts_tick: dict[str, int] | None = None,
    mean_virtual_cost_per_organism: float = 0.0,
    reproduction_attempts_tick: int = 0,
    reproduction_successes_tick: int = 0,
    reproduction_failures_by_reason_tick: dict[str, int] | None = None,
) -> TickMetrics:
    """Build an immutable TickMetrics snapshot from current simulation state."""
    pop = len(living)
    if pop > 0:
        energies = [o.energy for o in living]
        lengths = [len(o.genome) for o in living]
        ages = [o.age for o in living]
        length_dist = dict(sorted(Counter(lengths).items()))
        unique_g, div_ratio, shannon = compute_shannon_diversity(
            o.genome.signature() for o in living
        )
        mean_e = float(mean(energies))
        med_e = float(median(energies))
        len_min = min(lengths)
        len_max = max(lengths)
        mean_len = float(mean(lengths))
        mean_age = float(mean(ages))
        max_gen_live = max(o.generation for o in living)
    else:
        length_dist = {}
        unique_g, div_ratio, shannon = 0, 0.0, 0.0
        mean_e = 0.0
        med_e = 0.0
        len_min = 0
        len_max = 0
        mean_len = 0.0
        mean_age = 0.0
        max_gen_live = 0

    deceased_ages = [o.age for o in all_organisms if not o.alive]
    mean_lifespan = float(mean(deceased_ages)) if deceased_ages else 0.0

    return TickMetrics(
        tick=tick,
        population=pop,
        births=births,
        deaths=deaths_energy + deaths_lifespan,
        deaths_by_energy=deaths_energy,
        deaths_by_lifespan=deaths_lifespan,
        mean_energy=mean_e,
        median_energy=med_e,
        genome_length_min=len_min,
        genome_length_max=len_max,
        mean_genome_length=mean_len,
        genome_length_distribution=length_dist,
        unique_genomes=unique_g,
        genetic_diversity_ratio=div_ratio,
        shannon_diversity=shannon,
        mean_lifespan_deceased=mean_lifespan,
        mean_age_living=mean_age,
        max_generation_living=max_gen_live,
        max_lineage_depth=max_lineage_depth,
        instruction_counts=dict(sorted(instruction_counts.items())),
        total_virtual_execution_cost=tick_virtual_cost,
        cumulative_virtual_execution_cost=cumulative_virtual_cost,
        resources_consumed_tick=resources_consumed_tick,
        resources_replenished_tick=resources_replenished_tick,
        total_env_resources=total_env_resources,
        measured_wall_time_ms=measured_wall_time_ms,
        memory_used_bytes=memory_used_bytes,
        peak_memory_used_bytes_tick=peak_memory_used_bytes_tick or memory_used_bytes,
        memory_budget_bytes=memory_budget_bytes,
        memory_utilization=memory_utilization,
        memory_allocation_failures_cumulative=memory_allocation_failures_cumulative,
        execution_budget_per_tick=execution_budget_per_tick,
        execution_budget_utilization=execution_budget_utilization,
        execution_budget_throttles_tick=execution_budget_throttles_tick,
        instructions_attempted_tick=instructions_attempted_tick,
        instructions_executed_tick=instructions_executed_tick,
        instructions_blocked_by_budget_tick=instructions_blocked_by_budget_tick,
        instructions_rejected_by_energy_tick=instructions_rejected_by_energy_tick,
        throttled_instruction_counts_tick=dict(sorted((throttled_instruction_counts_tick or {}).items())),
        energy_rejected_instruction_counts_tick=dict(
            sorted((energy_rejected_instruction_counts_tick or {}).items())
        ),
        mean_virtual_cost_per_organism=mean_virtual_cost_per_organism,
        reproduction_attempts_tick=reproduction_attempts_tick,
        reproduction_successes_tick=reproduction_successes_tick,
        reproduction_failures_by_reason_tick=dict(sorted((reproduction_failures_by_reason_tick or {}).items())),
    )


def build_generation_summaries(all_organisms: list[Organism]) -> tuple[dict[int, int], list[GenerationSummary]]:
    """Aggregate population and cohort metrics by generation number."""
    by_gen: dict[int, list[Organism]] = {}
    for org in all_organisms:
        by_gen.setdefault(org.generation, []).append(org)

    pop_per_gen: dict[int, int] = {}
    summaries: list[GenerationSummary] = []
    for gen in sorted(by_gen):
        cohort = by_gen[gen]
        pop_per_gen[gen] = len(cohort)
        living_cnt = sum(1 for o in cohort if o.alive)
        dead_ages = [o.age for o in cohort if not o.alive]
        summaries.append(
            GenerationSummary(
                generation=gen,
                total_organisms=len(cohort),
                currently_living=living_cnt,
                mean_lifespan_deceased=float(mean(dead_ages)) if dead_ages else 0.0,
                total_reproductions=sum(o.reproduction_count for o in cohort),
                total_mutations=sum(len(o.mutation_history) for o in cohort),
            )
        )
    return pop_per_gen, summaries
