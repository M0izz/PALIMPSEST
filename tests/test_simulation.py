"""End-to-end simulation determinism, population limits, extinction, and evolution tests."""

from palimpsest.environment import EnvironmentConfig
from palimpsest.genome import make_genome
from palimpsest.hardware.profiles import DABAO_A0_MODEL, SOFTWARE_REFERENCE
from palimpsest.instruction_set import Instruction, Opcode
from palimpsest.interpreter import InterpreterConfig
from palimpsest.reproduction import ReproductionConfig
from palimpsest.simulation import Simulation, SimulationConfig


def _strip_wall_time(summary) -> tuple:
    """Compare all deterministic simulation outputs while excluding host wall-clock timing."""
    ticks = [
        (
            m.tick,
            m.population,
            m.births,
            m.deaths,
            m.deaths_by_energy,
            m.deaths_by_lifespan,
            m.mean_energy,
            m.median_energy,
            m.genome_length_distribution,
            m.unique_genomes,
            m.shannon_diversity,
            m.mean_lifespan_deceased,
            m.max_lineage_depth,
            m.instruction_counts,
            m.total_virtual_execution_cost,
            m.cumulative_virtual_execution_cost,
            m.resources_consumed_tick,
            m.resources_replenished_tick,
            m.total_env_resources,
        )
        for m in summary.tick_history
    ]
    return (
        summary.seed,
        summary.profile_name,
        summary.ticks_executed,
        summary.extinct_at_tick,
        summary.final_population,
        summary.total_births,
        summary.total_deaths,
        summary.total_mutations,
        summary.peak_population,
        summary.max_generation_reached,
        summary.max_lineage_depth,
        summary.cumulative_virtual_execution_cost,
        summary.cumulative_instruction_counts,
        summary.total_resources_consumed,
        summary.total_resources_replenished,
        summary.population_per_generation,
        ticks,
    )


def test_identical_seeds_produce_identical_simulation_results() -> None:
    cfg_a = SimulationConfig(seed=2026, ticks=60, initial_population=10)
    cfg_b = SimulationConfig(seed=2026, ticks=60, initial_population=10)

    sum_a = Simulation(cfg_a).run()
    sum_b = Simulation(cfg_b).run()

    assert _strip_wall_time(sum_a) == _strip_wall_time(sum_b)
    assert sum_a.total_measured_wall_time_ms >= 0.0
    assert sum_a.cumulative_virtual_execution_cost > 0


def test_different_seeds_diverge_under_mutation_and_stochasticity() -> None:
    cfg_a = SimulationConfig(
        seed=1,
        ticks=80,
        initial_population=12,
        reproduction=ReproductionConfig(mutation_rate=0.25),
    )
    cfg_b = SimulationConfig(
        seed=99999,
        ticks=80,
        initial_population=12,
        reproduction=ReproductionConfig(mutation_rate=0.25),
    )

    sum_a = Simulation(cfg_a).run()
    sum_b = Simulation(cfg_b).run()

    assert _strip_wall_time(sum_a) != _strip_wall_time(sum_b)


def test_population_cap_never_exceeded() -> None:
    cfg = SimulationConfig(
        seed=77,
        ticks=80,
        initial_population=8,
        initial_energy=30,
        max_energy=80,
        environment=EnvironmentConfig(
            width=6,
            height=6,
            initial_cell_resources=20,
            max_cell_resources=24,
            replenish_rate=4,
            cell_capacity=4,
            max_population=18,
        ),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=22,
            reproduction_energy_cost=10,
            offspring_initial_energy=18,
            min_reproduction_age=1,
            mutation_rate=0.05,
        ),
    )
    summary = Simulation(cfg).run()
    assert summary.peak_population <= 18
    assert all(m.population <= 18 for m in summary.tick_history)
    assert summary.total_births > 0


def test_resource_exhaustion_leads_to_extinction_without_artificial_rescue() -> None:
    # Non-replenishing scarce world + organisms that spend energy and cannot reproduce
    cfg = SimulationConfig(
        seed=11,
        ticks=100,
        initial_population=8,
        initial_energy=10,
        max_energy=40,
        max_lifespan=100,
        stop_on_extinction=True,
        environment=EnvironmentConfig(
            width=4,
            height=4,
            initial_cell_resources=0,
            initial_resource_jitter=0,
            max_cell_resources=10,
            replenish_rate=0,
        ),
        interpreter=InterpreterConfig(max_instructions_per_tick=4, basal_metabolic_cost=1),
    )
    noop_genome = make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.MOVE, 0)])
    summary = Simulation(cfg, founder_genomes=[noop_genome]).run()
    assert summary.final_population == 0
    assert summary.extinct_at_tick is not None
    assert summary.total_births == 0
    assert summary.total_deaths == 8
    assert summary.ticks_executed < 100


def test_simulation_runs_with_dabao_provisional_model_profile() -> None:
    cfg = SimulationConfig(
        seed=55,
        ticks=25,
        initial_population=6,
        hardware_profile=DABAO_A0_MODEL,
        environment=EnvironmentConfig(max_population=24),
    )
    summary = Simulation(cfg).run()
    assert summary.profile_name == "DABAO_A0_MODEL"
    assert summary.ticks_executed == 25
    assert SOFTWARE_REFERENCE.name == "SOFTWARE_REFERENCE"
