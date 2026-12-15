"""Bounded 2D spatial environment with finite replenishable resources and competition."""

from __future__ import annotations

from dataclasses import dataclass, field
import random
from typing import Optional


# N, E, S, W unit vectors matching MOVE/SENSE direction encoding 0..3
DIRECTION_DELTAS: tuple[tuple[int, int], ...] = (
    (0, -1),  # 0: North
    (1, 0),   # 1: East
    (0, 1),   # 2: South
    (-1, 0),  # 3: West
)


@dataclass
class Cell:
    """Single spatial cell holding finite resources and occupant organism IDs."""

    resources: int
    occupants: list[int] = field(default_factory=list)


@dataclass
class EnvironmentConfig:
    """Explicit rules governing spatial bounds, resource scarcity, and capacity."""

    width: int = 8
    height: int = 8
    initial_cell_resources: int = 12
    initial_resource_jitter: int = 4
    max_cell_resources: int = 24
    replenish_rate: int = 2
    cell_capacity: int = 3
    max_population: int = 64
    max_gather_per_op: int = 6
    max_cargo_resources: int = 24
    energy_per_resource: int = 3
    toroidal: bool = False

    def __post_init__(self) -> None:
        if self.width < 1 or self.height < 1:
            raise ValueError("Environment width and height must be >= 1")
        if self.initial_cell_resources < 0 or self.max_cell_resources < 0:
            raise ValueError("Resource capacities must be >= 0")
        if self.initial_cell_resources > self.max_cell_resources:
            raise ValueError("initial_cell_resources cannot exceed max_cell_resources")
        if self.initial_resource_jitter < 0:
            raise ValueError("initial_resource_jitter must be >= 0")
        if self.replenish_rate < 0:
            raise ValueError("replenish_rate must be >= 0")
        if self.cell_capacity < 1:
            raise ValueError("cell_capacity must be >= 1")
        if self.max_population < 1:
            raise ValueError("max_population must be >= 1")
        if self.max_gather_per_op < 1 or self.max_cargo_resources < 1:
            raise ValueError("Gather and cargo limits must be >= 1")
        if self.energy_per_resource < 1:
            raise ValueError("energy_per_resource must be >= 1")


class Environment:
    """Bounded grid world where organisms compete for limited spatial and metabolic resources."""

    def __init__(self, config: EnvironmentConfig, rng: random.Random) -> None:
        self.config = config
        self.grid: list[list[Cell]] = []
        self.total_resources_consumed = 0
        self.total_resources_replenished = 0

        for _y in range(config.height):
            row: list[Cell] = []
            for _x in range(config.width):
                jitter = (
                    rng.randint(-config.initial_resource_jitter, config.initial_resource_jitter)
                    if config.initial_resource_jitter > 0
                    else 0
                )
                amt = max(0, min(config.max_cell_resources, config.initial_cell_resources + jitter))
                row.append(Cell(resources=amt))
            self.grid.append(row)

    def in_bounds(self, x: int, y: int) -> bool:
        return 0 <= x < self.config.width and 0 <= y < self.config.height

    def resolve_coords(self, x: int, y: int) -> Optional[tuple[int, int]]:
        """Resolve coordinates according to toroidal or bounded geometry."""
        if self.config.toroidal:
            return (x % self.config.width, y % self.config.height)
        if self.in_bounds(x, y):
            return (x, y)
        return None

    def cell_at(self, x: int, y: int) -> Cell:
        if not self.in_bounds(x, y):
            raise IndexError(f"Coordinates ({x}, {y}) out of environment bounds")
        return self.grid[y][x]

    def total_resources(self) -> int:
        return sum(cell.resources for row in self.grid for cell in row)

    def total_occupants(self) -> int:
        return sum(len(cell.occupants) for row in self.grid for cell in row)

    def can_place(self, x: int, y: int) -> bool:
        return self.in_bounds(x, y) and len(self.grid[y][x].occupants) < self.config.cell_capacity

    def add_occupant(self, organism_id: int, x: int, y: int) -> bool:
        if not self.can_place(x, y):
            return False
        self.grid[y][x].occupants.append(organism_id)
        return True

    def remove_occupant(self, organism_id: int, x: int, y: int) -> None:
        if self.in_bounds(x, y):
            occ = self.grid[y][x].occupants
            if organism_id in occ:
                occ.remove(organism_id)

    def move_occupant(self, organism_id: int, from_x: int, from_y: int, direction: int) -> tuple[int, int, bool]:
        """Attempt to move an organism 1 cell in direction 0..3. Returns (new_x, new_y, moved)."""
        if not (0 <= direction < 4):
            return (from_x, from_y, False)
        dx, dy = DIRECTION_DELTAS[direction]
        target = self.resolve_coords(from_x + dx, from_y + dy)
        if target is None:
            return (from_x, from_y, False)
        tx, ty = target
        if (tx, ty) == (from_x, from_y):
            return (from_x, from_y, False)
        if not self.can_place(tx, ty):
            return (from_x, from_y, False)
        self.remove_occupant(organism_id, from_x, from_y)
        self.grid[ty][tx].occupants.append(organism_id)
        return (tx, ty, True)

    def best_neighbor_direction(self, x: int, y: int) -> int:
        """Return 0..3 for strictly richest adjacent cell, or 4 if current cell is >= all neighbors."""
        best_res = self.cell_at(x, y).resources
        best_dir = 4
        for direction, (dx, dy) in enumerate(DIRECTION_DELTAS):
            target = self.resolve_coords(x + dx, y + dy)
            if target is None:
                continue
            tx, ty = target
            res = self.cell_at(tx, ty).resources
            if res > best_res:
                best_res = res
                best_dir = direction
        return best_dir

    def find_reproduction_cell(self, parent_x: int, parent_y: int, prefer_adjacent: bool) -> Optional[tuple[int, int]]:
        """Select a valid placement cell for offspring, honoring cell_capacity."""
        candidates: list[tuple[int, int]] = []
        neighbors: list[tuple[int, int]] = []
        for dx, dy in DIRECTION_DELTAS:
            target = self.resolve_coords(parent_x + dx, parent_y + dy)
            if target is not None and target != (parent_x, parent_y):
                neighbors.append(target)

        if prefer_adjacent:
            candidates.extend(neighbors)
            candidates.append((parent_x, parent_y))
        else:
            candidates.append((parent_x, parent_y))
            candidates.extend(neighbors)

        for cx, cy in candidates:
            if self.can_place(cx, cy):
                return (cx, cy)
        return None

    def harvest(self, x: int, y: int, requested: int) -> int:
        """Remove up to requested resources from cell (x, y) and return amount harvested."""
        if requested <= 0:
            return 0
        cell = self.cell_at(x, y)
        taken = min(requested, cell.resources)
        cell.resources -= taken
        self.total_resources_consumed += taken
        return taken

    def replenish(self) -> int:
        """Replenish each cell by replenish_rate up to max_cell_resources. Returns units added."""
        added_this_tick = 0
        rate = self.config.replenish_rate
        cap = self.config.max_cell_resources
        if rate == 0:
            return 0
        for row in self.grid:
            for cell in row:
                if cell.resources < cap:
                    delta = min(rate, cap - cell.resources)
                    cell.resources += delta
                    added_this_tick += delta
        self.total_resources_replenished += added_this_tick
        return added_this_tick
