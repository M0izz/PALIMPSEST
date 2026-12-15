"""Tests for interpreter semantics, energy accounting, and execution bounds."""

import random

import pytest

from palimpsest.environment import Environment, EnvironmentConfig
from palimpsest.genome import Genome, GenomeValidationError, make_genome
from palimpsest.instruction_set import INSTRUCTION_SPECS, Instruction, Opcode
from palimpsest.interpreter import Interpreter, InterpreterConfig
from palimpsest.organism import Organism
from palimpsest.reproduction import ReproductionConfig


def _make_setup(
    genome: Genome,
    energy: int = 20,
    max_energy: int = 50,
    max_lifespan: int = 20,
    max_insns: int = 16,
    basal_cost: int = 1,
    cell_res: int = 10,
) -> tuple[Environment, Interpreter, Organism, random.Random]:
    rng = random.Random(101)
    env_cfg = EnvironmentConfig(
        width=4,
        height=4,
        initial_cell_resources=cell_res,
        initial_resource_jitter=0,
        max_cell_resources=20,
        replenish_rate=0,
        cell_capacity=3,
        max_population=16,
        max_gather_per_op=5,
        max_cargo_resources=12,
        energy_per_resource=3,
    )
    env = Environment(env_cfg, rng)
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=max_insns, basal_metabolic_cost=basal_cost),
        ReproductionConfig(),
    )
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=genome,
        energy=energy,
        max_energy=max_energy,
        max_lifespan=max_lifespan,
        x=1,
        y=1,
    )
    env.add_occupant(1, 1, 1)
    return env, interp, org, rng


def test_instruction_budget_enforced_per_tick() -> None:
    genome = make_genome([Instruction(Opcode.NOOP, 0)] * 4)
    env, interp, org, rng = _make_setup(genome, energy=100, max_insns=5, basal_cost=1)

    res = interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert res.instructions_executed == 5
    assert org.execution_count == 5
    expected_energy = 100 - 1 - 5 * INSTRUCTION_SPECS[Opcode.NOOP].energy_cost
    assert org.energy == expected_energy
    assert res.virtual_cost == 5 * INSTRUCTION_SPECS[Opcode.NOOP].virtual_cost


def test_sense_move_gather_metabolize_semantics() -> None:
    rng = random.Random(7)
    env_cfg = EnvironmentConfig(
        width=4,
        height=4,
        initial_cell_resources=2,
        initial_resource_jitter=0,
        max_cell_resources=20,
        replenish_rate=0,
        max_gather_per_op=5,
        energy_per_resource=4,
    )
    env = Environment(env_cfg, rng)
    # Place rich cell to the East of (1,1) -> (2,1)
    env.cell_at(2, 1).resources = 15

    genome = make_genome(
        [
            Instruction(Opcode.SENSE, 2),       # best neighbor -> East (1)
            Instruction(Opcode.MOVE, 4),        # move East to (2,1)
            Instruction(Opcode.GATHER, 4),      # gather 4 from (2,1) -> 11 left
            Instruction(Opcode.METABOLIZE, 3),  # metabolize 3 -> +12 energy, 1 cargo left
            Instruction(Opcode.HALT, 0),        # stop tick, reset PC=0
        ]
    )
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
    )
    org = Organism(organism_id=1, parent_id=None, genome=genome, energy=20, max_energy=40, max_lifespan=20, x=1, y=1)
    env.add_occupant(1, 1, 1)

    res = interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert org.r_sense == 1
    assert (org.x, org.y) == (2, 1)
    assert env.cell_at(2, 1).resources == 11
    assert org.stored_resources == 1
    # Energy: 20 - 1 (basal) - 1 (SENSE) - 2 (MOVE) - 1 (GATHER) - 1 (METABOLIZE) + 12 - 0 (HALT) = 26
    assert org.energy == 26
    assert org.pc == 0
    assert res.instructions_executed == 5


def test_skip_if_and_permanent_halt() -> None:
    genome = make_genome(
        [
            Instruction(Opcode.SENSE, 0),       # r_sense = 10 > 0
            Instruction(Opcode.SKIP_IF, 1),     # skips next instruction
            Instruction(Opcode.MOVE, 0),        # skipped!
            Instruction(Opcode.HALT, 1),        # permanently halt
        ]
    )
    env, interp, org, rng = _make_setup(genome, energy=20, basal_cost=1, cell_res=10)

    res1 = interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert (org.x, org.y) == (1, 1)  # MOVE was skipped
    assert org.permanently_halted is True
    assert res1.instructions_executed == 3  # SENSE, SKIP_IF, HALT

    # Subsequent tick executes 0 instructions, only ages & pays basal cost
    res2 = interp.execute_organism_tick(org, env, rng, tick=1, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert res2.instructions_executed == 0
    assert org.age == 2


def test_energy_exhaustion_and_lifespan_death() -> None:
    # Energy exhaustion during instruction execution
    g_starve = make_genome([Instruction(Opcode.MOVE, 0), Instruction(Opcode.WAIT, 0)])
    env, interp, org, rng = _make_setup(g_starve, energy=2, basal_cost=1)
    interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert org.alive is False
    assert org.death_cause == "energy_exhausted"

    # Lifespan exhaustion
    g_wait = make_genome([Instruction(Opcode.WAIT, 0)])
    env2, interp2, org2, rng2 = _make_setup(g_wait, energy=50, max_lifespan=3, basal_cost=1)
    for t in range(3):
        interp2.execute_organism_tick(org2, env2, rng2, tick=t, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    assert org2.alive is False
    assert org2.death_cause == "lifespan_reached"
    assert org2.age == 3


def test_interpreter_rejects_tampered_malformed_genome() -> None:
    bad_inst = object.__new__(Instruction)
    object.__setattr__(bad_inst, "opcode", Opcode.MOVE)
    object.__setattr__(bad_inst, "operand", 99)
    tampered = Genome(instructions=(bad_inst,))

    env, interp, org, rng = _make_setup(tampered, energy=20)
    with pytest.raises(GenomeValidationError):
        interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
