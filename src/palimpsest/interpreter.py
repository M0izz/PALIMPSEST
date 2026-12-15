"""Deterministic bounded virtual machine interpreter for organism genomes."""

from __future__ import annotations

from dataclasses import dataclass, field
import random
from typing import Callable, Optional

from .environment import Environment
from .genome import DEFAULT_MAX_GENOME_LENGTH, DEFAULT_MIN_GENOME_LENGTH, validate_genome
from .instruction_set import Opcode, get_spec, validate_instruction
from .mutation import apply_self_mutation
from .organism import Organism
from .reproduction import ReproductionConfig, attempt_reproduction
from .substrate import ExecutionCostProfile


@dataclass(frozen=True)
class InterpreterConfig:
    """Strict execution bounds enforced on every organism per timestep."""

    max_instructions_per_tick: int = 16
    basal_metabolic_cost: int = 1
    min_genome_length: int = DEFAULT_MIN_GENOME_LENGTH
    max_genome_length: int = DEFAULT_MAX_GENOME_LENGTH

    def __post_init__(self) -> None:
        if self.max_instructions_per_tick < 1:
            raise ValueError("max_instructions_per_tick must be >= 1")
        if self.basal_metabolic_cost < 0:
            raise ValueError("basal_metabolic_cost must be >= 0")
        if self.min_genome_length < 1 or self.max_genome_length < self.min_genome_length:
            raise ValueError("Invalid genome length limits")


@dataclass
class TickExecutionResult:
    """Summary of one organism's execution during a single timestep."""

    instructions_attempted: int = 0
    instructions_executed: int = 0
    instructions_blocked_by_budget: int = 0
    instructions_rejected_by_energy: int = 0
    virtual_cost: int = 0
    instruction_counts: dict[str, int] = field(default_factory=dict)
    throttled_instruction_counts: dict[str, int] = field(default_factory=dict)
    energy_rejected_instruction_counts: dict[str, int] = field(default_factory=dict)
    spawned_children: list[Organism] = field(default_factory=list)
    throttled_by_execution_budget: bool = False
    reproduction_failures_by_reason: dict[str, int] = field(default_factory=dict)


class Interpreter:
    """Executes organism genomes step-by-step under strict resource and operand bounds."""

    def __init__(
        self,
        interpreter_config: InterpreterConfig,
        reproduction_config: ReproductionConfig,
        execution_profile: Optional[ExecutionCostProfile] = None,
    ) -> None:
        self.config = interpreter_config
        self.repro_config = reproduction_config
        self.execution_profile = execution_profile

    def execute_organism_tick(
        self,
        organism: Organism,
        env: Environment,
        rng: random.Random,
        tick: int,
        allocate_organism_id: Callable[[], int],
        current_population_getter: Callable[[], int],
        memory_check: Optional[Callable[[int], bool]] = None,
        genome_growth_check: Optional[Callable[[int, int], bool]] = None,
        on_memory_failure: Optional[Callable[[], None]] = None,
        on_memory_allocated: Optional[Callable[[int], None]] = None,
    ) -> TickExecutionResult:
        """Execute up to `max_instructions_per_tick` instructions for one living organism."""
        result = TickExecutionResult()
        if not organism.alive:
            return result

        organism.reproduced_this_tick = False

        # Validate genome length and instructions before stepping
        validate_genome(
            organism.genome,
            min_length=self.config.min_genome_length,
            max_length=self.config.max_genome_length,
        )

        # Basal metabolic upkeep for staying alive this tick
        if self.config.basal_metabolic_cost > 0:
            if organism.energy <= self.config.basal_metabolic_cost:
                organism.energy = 0
                organism.kill(tick, "energy_exhausted")
                return result
            organism.energy -= self.config.basal_metabolic_cost

        if not organism.permanently_halted:
            budget = self.config.max_instructions_per_tick
            while budget > 0 and organism.alive and not organism.permanently_halted:
                genome_len = len(organism.genome)
                if organism.pc >= genome_len:
                    organism.pc %= genome_len

                inst = organism.genome[organism.pc]
                validate_instruction(inst)
                spec = get_spec(inst.opcode)
                result.instructions_attempted += 1
                vcost = (
                    self.execution_profile.cost_for(inst.opcode)
                    if self.execution_profile is not None
                    else spec.virtual_cost
                )
                vbudget = (
                    self.execution_profile.virtual_budget_per_tick
                    if self.execution_profile is not None
                    else None
                )
                if vbudget is not None and (result.virtual_cost + vcost) > vbudget:
                    result.throttled_by_execution_budget = True
                    result.instructions_blocked_by_budget += 1
                    result.throttled_instruction_counts[spec.name] = (
                        result.throttled_instruction_counts.get(spec.name, 0) + 1
                    )
                    break

                if organism.energy < spec.energy_cost:
                    result.instructions_rejected_by_energy += 1
                    result.energy_rejected_instruction_counts[spec.name] = (
                        result.energy_rejected_instruction_counts.get(spec.name, 0) + 1
                    )
                    organism.energy = 0
                    organism.kill(tick, "energy_exhausted")
                    break

                organism.energy -= spec.energy_cost
                organism.execution_count += 1
                organism.virtual_cost_total += vcost
                result.instructions_executed += 1
                result.virtual_cost += vcost
                result.instruction_counts[spec.name] = result.instruction_counts.get(spec.name, 0) + 1
                budget -= 1

                advance = 1
                yield_tick = False

                if inst.opcode == Opcode.NOOP:
                    pass
                elif inst.opcode == Opcode.SENSE:
                    if inst.operand == 0:
                        organism.r_sense = env.cell_at(organism.x, organism.y).resources
                    elif inst.operand == 1:
                        organism.r_sense = len(env.cell_at(organism.x, organism.y).occupants)
                    elif inst.operand == 2:
                        organism.r_sense = env.best_neighbor_direction(organism.x, organism.y)
                    elif inst.operand == 3:
                        organism.r_sense = organism.energy
                elif inst.opcode == Opcode.MOVE:
                    direction = (organism.r_sense if organism.r_sense < 4 else -1) if inst.operand == 4 else inst.operand
                    new_x, new_y, _moved = env.move_occupant(
                        organism.organism_id, organism.x, organism.y, direction
                    )
                    organism.x = new_x
                    organism.y = new_y
                elif inst.opcode == Opcode.GATHER:
                    want = env.config.max_gather_per_op if inst.operand == 0 else inst.operand
                    cargo_room = max(0, env.config.max_cargo_resources - organism.stored_resources)
                    taken = env.harvest(organism.x, organism.y, min(want, cargo_room))
                    organism.stored_resources += taken
                elif inst.opcode == Opcode.METABOLIZE:
                    want = organism.stored_resources if inst.operand == 0 else inst.operand
                    units = min(want, organism.stored_resources)
                    if units > 0:
                        organism.stored_resources -= units
                        gained = units * env.config.energy_per_resource
                        organism.energy = min(organism.max_energy, organism.energy + gained)
                elif inst.opcode == Opcode.REPRODUCE:
                    child = attempt_reproduction(
                        parent=organism,
                        env=env,
                        rng=rng,
                        config=self.repro_config,
                        next_organism_id=allocate_organism_id,
                        current_population=current_population_getter(),
                        tick=tick,
                        prefer_adjacent=(inst.operand == 1),
                        memory_check=memory_check,
                        on_memory_failure=on_memory_failure,
                        on_memory_allocated=on_memory_allocated,
                        failure_reason_counts=result.reproduction_failures_by_reason,
                    )
                    if child is not None:
                        result.spawned_children.append(child)
                elif inst.opcode == Opcode.MUTATE:
                    new_genome, event = apply_self_mutation(
                        genome=organism.genome,
                        rng=rng,
                        mode=inst.operand,
                        pc=organism.pc,
                        tick=tick,
                        min_length=self.config.min_genome_length,
                        max_length=self.config.max_genome_length,
                    )
                    if (
                        len(new_genome) > len(organism.genome)
                        and genome_growth_check is not None
                        and not genome_growth_check(len(organism.genome), len(new_genome))
                    ):
                        if on_memory_failure is not None:
                            on_memory_failure()
                    else:
                        organism.genome = new_genome
                        organism.mutation_history.append(event)
                elif inst.opcode == Opcode.SKIP_IF:
                    cond = False
                    if inst.operand == 0:
                        cond = organism.r_sense == 0
                    elif inst.operand == 1:
                        cond = organism.r_sense > 0
                    elif inst.operand == 2:
                        cond = organism.stored_resources == 0
                    elif inst.operand == 3:
                        cond = organism.energy >= self.repro_config.reproduction_energy_threshold
                    if cond:
                        advance = 2
                elif inst.opcode == Opcode.WAIT:
                    yield_tick = True
                elif inst.opcode == Opcode.HALT:
                    if inst.operand == 0:
                        organism.pc = 0
                        advance = 0
                        yield_tick = True
                    else:
                        organism.permanently_halted = True
                        advance = 0
                        yield_tick = True

                if advance > 0 and len(organism.genome) > 0:
                    organism.pc = (organism.pc + advance) % len(organism.genome)

                if organism.energy <= 0:
                    organism.energy = 0
                    organism.kill(tick, "energy_exhausted")
                    break

                if yield_tick:
                    break

        if organism.alive:
            organism.age += 1
            if organism.age >= organism.max_lifespan:
                organism.kill(tick, "lifespan_reached")

        return result
