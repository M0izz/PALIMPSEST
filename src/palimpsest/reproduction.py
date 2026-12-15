"""Asexual reproduction mechanics with explicit energy, age, and capacity enforcement."""

from __future__ import annotations

from dataclasses import dataclass
import random
from typing import Callable, Optional

from .environment import Environment
from .genome import DEFAULT_MAX_GENOME_LENGTH, DEFAULT_MIN_GENOME_LENGTH
from .mutation import mutate_genome
from .organism import Organism


@dataclass(frozen=True)
class ReproductionConfig:
    """Rules governing asexual reproduction energy costs, thresholds, and mutation."""

    reproduction_energy_threshold: int = 30
    reproduction_energy_cost: int = 16
    offspring_initial_energy: int = 14
    min_reproduction_age: int = 2
    mutation_rate: float = 0.05
    min_genome_length: int = DEFAULT_MIN_GENOME_LENGTH
    max_genome_length: int = DEFAULT_MAX_GENOME_LENGTH

    def __post_init__(self) -> None:
        if self.reproduction_energy_threshold < 1:
            raise ValueError("reproduction_energy_threshold must be >= 1")
        if self.reproduction_energy_cost < 1:
            raise ValueError("reproduction_energy_cost must be >= 1")
        if self.reproduction_energy_cost > self.reproduction_energy_threshold:
            raise ValueError("reproduction_energy_cost cannot exceed reproduction_energy_threshold")
        if self.offspring_initial_energy < 1:
            raise ValueError("offspring_initial_energy must be >= 1")
        if self.min_reproduction_age < 0:
            raise ValueError("min_reproduction_age must be >= 0")
        if not (0.0 <= self.mutation_rate <= 1.0):
            raise ValueError("mutation_rate must be in [0.0, 1.0]")


def attempt_reproduction(
    parent: Organism,
    env: Environment,
    rng: random.Random,
    config: ReproductionConfig,
    next_organism_id: int | Callable[[], int],
    current_population: int,
    tick: int,
    prefer_adjacent: bool = False,
    memory_check: Optional[Callable[[int], bool]] = None,
    on_memory_failure: Optional[Callable[[], None]] = None,
    on_memory_allocated: Optional[Callable[[int], None]] = None,
    failure_reason_counts: Optional[dict[str, int]] = None,
) -> Optional[Organism]:
    """Attempt asexual reproduction for `parent`.

    Returns a newly created child Organism placed in `env`, or None if any requirement fails.
    """
    parent.reproduction_attempts += 1

    def _fail(reason: str) -> None:
        parent.reproduction_failures += 1
        if failure_reason_counts is not None:
            failure_reason_counts[reason] = failure_reason_counts.get(reason, 0) + 1

    if not parent.alive:
        _fail("dead")
        return None
    if parent.reproduced_this_tick:
        _fail("already_reproduced")
        return None
    if parent.energy < config.reproduction_energy_threshold:
        _fail("low_energy")
        return None
    if parent.age < config.min_reproduction_age:
        _fail("low_age")
        return None
    if current_population >= env.config.max_population:
        _fail("max_population")
        return None

    target_cell = env.find_reproduction_cell(parent.x, parent.y, prefer_adjacent=prefer_adjacent)
    if target_cell is None:
        _fail("cell_full")
        return None

    cx, cy = target_cell
    child_genome, events = mutate_genome(
        parent.genome,
        rng=rng,
        mutation_rate=config.mutation_rate,
        min_length=config.min_genome_length,
        max_length=config.max_genome_length,
        tick=tick,
        source="inherited",
    )

    if memory_check is not None and not memory_check(len(child_genome)):
        if on_memory_failure is not None:
            on_memory_failure()
        _fail("memory_budget")
        return None

    child_id = next_organism_id() if callable(next_organism_id) else next_organism_id
    if not env.add_occupant(child_id, cx, cy):
        _fail("cell_full")
        return None

    if on_memory_allocated is not None:
        on_memory_allocated(len(child_genome))

    parent.energy -= config.reproduction_energy_cost
    parent.reproduction_count += 1
    parent.reproduced_this_tick = True

    child = Organism(
        organism_id=child_id,
        parent_id=parent.organism_id,
        genome=child_genome,
        energy=min(parent.max_energy, config.offspring_initial_energy),
        max_energy=parent.max_energy,
        max_lifespan=parent.max_lifespan,
        x=cx,
        y=cy,
        generation=parent.generation + 1,
        birth_tick=tick,
        mutation_history=list(events),
    )
    return child
