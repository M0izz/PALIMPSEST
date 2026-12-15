"""Edge-case correctness tests added during M1.1.1 audit."""

import random

from palimpsest.environment import Environment, EnvironmentConfig
from palimpsest.genome import make_genome
from palimpsest.instruction_set import Instruction, Opcode
from palimpsest.interpreter import Interpreter, InterpreterConfig
from palimpsest.organism import Organism
from palimpsest.reproduction import ReproductionConfig
from palimpsest.simulation import Simulation, SimulationConfig


def test_failed_reproduction_does_not_burn_organism_ids_and_charges_once() -> None:
    # Energy starts at 10 (below threshold 30), so REPRODUCE fails repeatedly without burning IDs
    g = make_genome([Instruction(Opcode.REPRODUCE, 0), Instruction(Opcode.HALT, 0)])
    cfg = SimulationConfig(
        seed=12,
        ticks=5,
        initial_population=2,
        initial_energy=10,
        max_energy=40,
        max_lifespan=20,
        interpreter=InterpreterConfig(max_instructions_per_tick=8, basal_metabolic_cost=1),
        reproduction=ReproductionConfig(reproduction_energy_threshold=30, reproduction_energy_cost=16),
    )
    sim = Simulation(cfg, founder_genomes=[g])
    summary = sim.run()

    assert summary.total_births == 0
    assert [o.organism_id for o in sim.organisms] == [1, 2]
    # Next ID to allocate should still be 3 (not inflated by failed attempts)
    assert sim._allocate_id() == 3
    for org in sim.organisms:
        assert org.reproduction_attempts > 0
        assert org.reproduction_failures == org.reproduction_attempts
        assert org.reproduction_count == 0


def test_resource_and_population_conservation_invariants() -> None:
    cfg = SimulationConfig(
        seed=20261215,
        ticks=60,
        initial_population=12,
        reproduction=ReproductionConfig(mutation_rate=0.06),
    )
    sim = Simulation(cfg)
    initial_res = sim.env.total_resources()
    summary = sim.run()
    final_res = sim.env.total_resources()

    assert initial_res + summary.total_resources_replenished - summary.total_resources_consumed == final_res
    assert sim.env.total_occupants() == len(sim.living)
    assert len(sim.living) == cfg.initial_population + summary.total_births - summary.total_deaths
    assert [o.organism_id for o in sim.organisms] == list(range(1, len(sim.organisms) + 1))

    for org in sim.organisms:
        assert 0 <= org.energy <= cfg.max_energy
        assert 0 <= org.stored_resources <= cfg.environment.max_cargo_resources
        if org.alive:
            assert org.energy > 0
            assert org.age < cfg.max_lifespan


def test_newborn_does_not_execute_in_birth_tick() -> None:
    g = make_genome([Instruction(Opcode.REPRODUCE, 0), Instruction(Opcode.HALT, 0)])
    cfg = SimulationConfig(
        seed=33,
        ticks=1,
        initial_population=1,
        initial_energy=40,
        max_energy=60,
        max_lifespan=20,
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=30,
            reproduction_energy_cost=15,
            offspring_initial_energy=15,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
    )
    sim = Simulation(cfg, founder_genomes=[g])
    m0 = sim.step()
    assert m0.births == 1
    assert m0.population == 2
    child = sim.organisms[1]
    assert child.birth_tick == 0
    assert child.execution_count == 0
    assert child.age == 0

    m1 = sim.step()
    assert m1.tick == 1
    assert child.execution_count >= 1
    assert child.age == 1


def test_skip_if_circular_wrap_and_single_instruction_genome() -> None:
    rng = random.Random(4)
    env = Environment(EnvironmentConfig(width=2, height=2, initial_cell_resources=10, initial_resource_jitter=0), rng)
    interp = Interpreter(InterpreterConfig(max_instructions_per_tick=3, basal_metabolic_cost=0), ReproductionConfig())

    # 3-instruction genome where SKIP_IF at index 2 wraps around to index 1
    g3 = make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.NOOP, 0), Instruction(Opcode.SKIP_IF, 0)])
    org3 = Organism(1, None, g3, energy=20, max_energy=40, max_lifespan=10, x=0, y=0, pc=2, r_sense=0)
    env.add_occupant(1, 0, 0)
    interp.execute_organism_tick(org3, env, rng, tick=0, allocate_organism_id=lambda: 9, current_population_getter=lambda: 1)
    # tick step 1: pc=2 SKIP_IF(0) true -> pc=(2+2)%3=1; step 2: pc=1 NOOP -> pc=2; step 3: pc=2 SKIP_IF -> pc=1
    assert org3.pc == 1

    # 1-instruction genome with SKIP_IF always wraps safely to pc=0
    g1 = make_genome([Instruction(Opcode.SKIP_IF, 0)])
    org1 = Organism(2, None, g1, energy=20, max_energy=40, max_lifespan=10, x=1, y=0, pc=0, r_sense=0)
    env.add_occupant(2, 1, 0)
    interp.execute_organism_tick(org1, env, rng, tick=0, allocate_organism_id=lambda: 9, current_population_getter=lambda: 2)
    assert org1.pc == 0
    assert org1.execution_count == 3


def test_self_mutate_updates_inherited_genome_and_isolates_history() -> None:
    g = make_genome(
        [
            Instruction(Opcode.MUTATE, 2),
            Instruction(Opcode.NOOP, 0),
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.HALT, 0),
        ]
    )
    cfg = SimulationConfig(
        seed=7,
        ticks=1,
        initial_population=1,
        initial_energy=40,
        max_energy=60,
        max_lifespan=20,
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=30,
            reproduction_energy_cost=14,
            offspring_initial_energy=14,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
    )
    sim = Simulation(cfg, founder_genomes=[g])
    sim.step()
    parent, child = sim.organisms[0], sim.organisms[1]
    assert len(parent.mutation_history) == 1
    assert parent.mutation_history[0].source == "self_mutate"
    assert child.genome == parent.genome
    assert child.mutation_history == []


def test_lineage_records_identical_across_same_seed() -> None:
    cfg_a = SimulationConfig(seed=404, ticks=50, initial_population=8, reproduction=ReproductionConfig(mutation_rate=0.1))
    cfg_b = SimulationConfig(seed=404, ticks=50, initial_population=8, reproduction=ReproductionConfig(mutation_rate=0.1))

    sim_a = Simulation(cfg_a)
    sim_b = Simulation(cfg_b)
    sim_a.run()
    sim_b.run()

    assert sim_a.lineage.nodes == sim_b.lineage.nodes


def test_gather_cargo_cap_and_metabolize_energy_cap() -> None:
    rng = random.Random(1)
    env = Environment(
        EnvironmentConfig(
            width=2,
            height=2,
            initial_cell_resources=20,
            initial_resource_jitter=0,
            max_cell_resources=20,
            max_cargo_resources=5,
            energy_per_resource=4,
        ),
        rng,
    )
    interp = Interpreter(InterpreterConfig(max_instructions_per_tick=4, basal_metabolic_cost=0), ReproductionConfig())
    g = make_genome([Instruction(Opcode.GATHER, 16), Instruction(Opcode.METABOLIZE, 0), Instruction(Opcode.HALT, 0)])
    org = Organism(1, None, g, energy=15, max_energy=20, max_lifespan=10, x=0, y=0)
    env.add_occupant(1, 0, 0)

    interp.execute_organism_tick(org, env, rng, tick=0, allocate_organism_id=lambda: 2, current_population_getter=lambda: 1)
    # Cargo capped at 5 -> harvested 5 (15 left in cell), energy: 15 - 1(GATHER) - 1(METABOLIZE) + 20 -> clamped at 20
    assert env.cell_at(0, 0).resources == 15
    assert org.stored_resources == 0
    assert org.energy == 20


def test_zero_ticks_and_empty_population_edge_cases() -> None:
    s0 = Simulation(SimulationConfig(seed=1, ticks=0, initial_population=0)).run()
    assert s0.ticks_executed == 0
    assert s0.final_population == 0
    assert s0.tick_history == []

    s_empty = Simulation(SimulationConfig(seed=1, ticks=3, initial_population=0, stop_on_extinction=False)).run()
    assert s_empty.ticks_executed == 3
    assert s_empty.extinct_at_tick == 0
    assert all(m.population == 0 and m.mean_energy == 0.0 and m.total_virtual_execution_cost == 0 for m in s_empty.tick_history)
