"""Tests for environment capacity, resource competition, and reproduction rules."""

import random

from palimpsest.environment import Environment, EnvironmentConfig
from palimpsest.genome import default_forager_genome, make_genome
from palimpsest.instruction_set import Instruction, Opcode
from palimpsest.organism import Organism
from palimpsest.reproduction import ReproductionConfig, attempt_reproduction


def test_environment_boundaries_and_cell_capacity() -> None:
    rng = random.Random(5)
    env = Environment(
        EnvironmentConfig(width=2, height=2, cell_capacity=1, initial_resource_jitter=0),
        rng,
    )
    assert env.add_occupant(1, 0, 0) is True
    assert env.add_occupant(2, 0, 0) is False  # cell full

    # Moving out of bounded grid (North from 0,0) fails cleanly
    nx, ny, moved = env.move_occupant(1, 0, 0, direction=0)
    assert (nx, ny, moved) == (0, 0, False)

    # Moving into an occupied capacity-1 cell fails cleanly
    assert env.add_occupant(3, 1, 0) is True
    nx2, ny2, moved2 = env.move_occupant(1, 0, 0, direction=1)
    assert (nx2, ny2, moved2) == (0, 0, False)


def test_reproduction_inheritance_and_failure_conditions() -> None:
    rng = random.Random(17)
    env = Environment(
        EnvironmentConfig(width=2, height=2, cell_capacity=2, max_population=3),
        rng,
    )
    repro_cfg = ReproductionConfig(
        reproduction_energy_threshold=25,
        reproduction_energy_cost=12,
        offspring_initial_energy=10,
        min_reproduction_age=2,
        mutation_rate=0.5,
    )
    parent = Organism(
        organism_id=1,
        parent_id=None,
        genome=default_forager_genome(),
        energy=20,  # below threshold
        max_energy=60,
        max_lifespan=50,
        x=0,
        y=0,
        age=1,  # below min_reproduction_age
    )
    env.add_occupant(1, 0, 0)

    # Fails on low energy
    assert attempt_reproduction(parent, env, rng, repro_cfg, 2, 1, tick=1) is None
    assert parent.reproduction_failures == 1

    # Fails on age
    parent.energy = 30
    assert attempt_reproduction(parent, env, rng, repro_cfg, 2, 1, tick=1) is None
    assert parent.reproduction_failures == 2

    # Succeeds when threshold and age are met
    parent.age = 2
    child = attempt_reproduction(parent, env, rng, repro_cfg, 2, 1, tick=2)
    assert child is not None
    assert child.parent_id == 1
    assert child.generation == 1
    assert child.energy == 10
    assert parent.energy == 18
    assert parent.reproduction_count == 1
    assert parent.reproduced_this_tick is True

    # Cannot reproduce twice in same tick
    assert attempt_reproduction(parent, env, rng, repro_cfg, 3, 2, tick=2) is None

    # Fails when global max_population reached
    parent.reproduced_this_tick = False
    parent.energy = 30
    assert attempt_reproduction(parent, env, rng, repro_cfg, 3, 3, tick=3) is None


def test_reproduction_respects_local_and_adjacent_cell_capacity() -> None:
    rng = random.Random(3)
    # 1x1 grid with cell_capacity=1: nowhere for offspring
    env = Environment(EnvironmentConfig(width=1, height=1, cell_capacity=1, max_population=10), rng)
    parent = Organism(
        organism_id=1,
        parent_id=None,
        genome=make_genome([Instruction(Opcode.REPRODUCE, 0)]),
        energy=40,
        max_energy=60,
        max_lifespan=50,
        x=0,
        y=0,
        age=5,
    )
    env.add_occupant(1, 0, 0)
    child = attempt_reproduction(parent, env, rng, ReproductionConfig(), 2, 1, tick=5)
    assert child is None
    assert parent.reproduction_failures == 1
