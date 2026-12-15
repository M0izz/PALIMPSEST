"""Parent-child lineage tracking and genealogy queries."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Optional

from .organism import Organism


@dataclass
class LineageNode:
    """Immutable-parentage genealogy record for a single organism."""

    organism_id: int
    parent_id: Optional[int]
    founder_id: int
    generation: int
    birth_tick: int
    initial_genome_length: int
    inherited_mutation_count: int
    death_tick: Optional[int] = None
    death_cause: Optional[str] = None
    children_ids: list[int] = field(default_factory=list)


class LineageTracker:
    """Maintains an auditable tree/forest of founder and descendant lineages."""

    def __init__(self) -> None:
        self.nodes: dict[int, LineageNode] = {}

    def record_organism(self, organism: Organism) -> LineageNode:
        """Register a newly created founder or offspring organism."""
        if organism.organism_id in self.nodes:
            raise ValueError(f"Duplicate organism_id {organism.organism_id} in lineage")

        if organism.parent_id is None:
            founder_id = organism.organism_id
        else:
            parent_node = self.nodes.get(organism.parent_id)
            if parent_node is None:
                raise KeyError(
                    f"Parent ID {organism.parent_id} not registered before child {organism.organism_id}"
                )
            founder_id = parent_node.founder_id
            parent_node.children_ids.append(organism.organism_id)

        node = LineageNode(
            organism_id=organism.organism_id,
            parent_id=organism.parent_id,
            founder_id=founder_id,
            generation=organism.generation,
            birth_tick=organism.birth_tick,
            initial_genome_length=len(organism.genome),
            inherited_mutation_count=len(organism.mutation_history),
        )
        self.nodes[organism.organism_id] = node
        return node

    def record_death(self, organism: Organism) -> None:
        """Record final death tick and cause on an organism's lineage node."""
        node = self.nodes.get(organism.organism_id)
        if node is not None and not organism.alive:
            node.death_tick = organism.death_tick
            node.death_cause = organism.death_cause

    def ancestors(self, organism_id: int) -> list[int]:
        """Return ancestor IDs from immediate parent up to founder."""
        chain: list[int] = []
        current = self.nodes[organism_id].parent_id
        while current is not None:
            chain.append(current)
            current = self.nodes[current].parent_id
        return chain

    def children(self, organism_id: int) -> tuple[int, ...]:
        """Return direct offspring IDs of organism_id."""
        return tuple(self.nodes[organism_id].children_ids)

    def max_lineage_depth(self, organism_ids: Optional[list[int]] = None) -> int:
        """Return maximum generation depth across tracked (or specified) organisms."""
        if organism_ids is None:
            if not self.nodes:
                return 0
            return max(node.generation for node in self.nodes.values())
        if not organism_ids:
            return 0
        return max(self.nodes[oid].generation for oid in organism_ids if oid in self.nodes)

    def living_founder_clades(self, living_ids: list[int]) -> dict[int, int]:
        """Count living organisms grouped by their original founder ID."""
        clades: dict[int, int] = {}
        for oid in living_ids:
            node = self.nodes.get(oid)
            if node is not None:
                clades[node.founder_id] = clades.get(node.founder_id, 0) + 1
        return clades
