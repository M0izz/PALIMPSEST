"""Organism state model for PALIMPSEST."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Optional

from .genome import Genome
from .instruction_set import Instruction


@dataclass(frozen=True)
class MutationEvent:
    """Auditable record of a single genome mutation."""

    tick: int
    source: str  # "inherited" or "self_mutate"
    op_type: str  # "substitute", "insert", or "delete"
    index: int
    old_instruction: Optional[Instruction]
    new_instruction: Optional[Instruction]


@dataclass
class Organism:
    """Executable digital organism with explicit metabolic, spatial, and lineage state."""

    organism_id: int
    parent_id: Optional[int]
    genome: Genome
    energy: int
    max_energy: int
    max_lifespan: int
    x: int
    y: int
    generation: int = 0
    birth_tick: int = 0
    age: int = 0
    stored_resources: int = 0
    pc: int = 0
    r_sense: int = 0
    execution_count: int = 0
    virtual_cost_total: int = 0
    reproduction_count: int = 0
    reproduction_attempts: int = 0
    reproduction_failures: int = 0
    reproduced_this_tick: bool = False
    mutation_history: list[MutationEvent] = field(default_factory=list)
    alive: bool = True
    permanently_halted: bool = False
    death_tick: Optional[int] = None
    death_cause: Optional[str] = None

    @property
    def is_founder(self) -> bool:
        return self.parent_id is None

    def kill(self, tick: int, cause: str) -> None:
        """Transition organism cleanly to deceased state."""
        if self.alive:
            self.alive = False
            self.death_tick = tick
            self.death_cause = cause
