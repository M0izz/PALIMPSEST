"""Tests for M1.2 substrate-pressure models: memory budgets, execution costs, and baseline invariance."""

from __future__ import annotations

import random

import pytest

from palimpsest import (
    INSTRUCTION_SPECS,
    SOFTWARE_REFERENCE,
    Environment,
    EnvironmentConfig,
    ExecutionCostProfile,
    Instruction,
    Interpreter,
    InterpreterConfig,
    MemoryAccountant,
    MemoryBudgetConfig,
    Opcode,
    Organism,
    Provenance,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    TrackedParameter,
    asymmetric_experimental_execution_profile,
    default_forager_genome,
    make_genome,
    uniform_capped_execution_profile,
    uniform_reference_execution_profile,
)


def _exploratory_mutator_genome():
    return make_genome(
        [
            Instruction(Opcode.SENSE, 2),
            Instruction(Opcode.MOVE, 4),
            Instruction(Opcode.GATHER, 0),
            Instruction(Opcode.METABOLIZE, 0),
            Instruction(Opcode.SKIP_IF, 3),
            Instruction(Opcode.HALT, 0),
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.MUTATE, 1),
            Instruction(Opcode.HALT, 0),
        ]
    )


def _baseline_config(
    seed: int = 20261215,
    memory_budget: MemoryBudgetConfig | None = None,
    execution_profile: ExecutionCostProfile | None = None,
) -> SimulationConfig:
    return SimulationConfig(
        seed=seed,
        ticks=120,
        initial_population=16,
        initial_energy=24,
        max_energy=64,
        max_lifespan=60,
        stop_on_extinction=True,
        hardware_profile=SOFTWARE_REFERENCE,
        environment=EnvironmentConfig(
            width=10,
            height=10,
            initial_cell_resources=14,
            initial_resource_jitter=4,
            max_cell_resources=24,
            replenish_rate=2,
            cell_capacity=3,
            max_population=64,
            max_gather_per_op=6,
            max_cargo_resources=24,
            energy_per_resource=3,
        ),
        interpreter=InterpreterConfig(
            max_instructions_per_tick=16,
            basal_metabolic_cost=1,
            min_genome_length=1,
            max_genome_length=64,
        ),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=28,
            reproduction_energy_cost=14,
            offspring_initial_energy=14,
            min_reproduction_age=2,
            mutation_rate=0.06,
            min_genome_length=1,
            max_genome_length=64,
        ),
        memory_budget=memory_budget,
        execution_profile=execution_profile,
    )


def test_provenance_experimental_and_memory_budget_bounds() -> None:
    tp = TrackedParameter(10, Provenance.EXPERIMENTAL, "Experimental substrate parameter")
    assert tp.provenance == Provenance.EXPERIMENTAL

    with pytest.raises(ValueError):
        MemoryBudgetConfig(total_budget_bytes=-1)

    with pytest.raises(ValueError):
        MemoryBudgetConfig(total_budget_bytes=2_097_153)

    cfg = MemoryBudgetConfig(total_budget_bytes=8192)
    assert cfg.device_sram_reference_bytes.provenance == Provenance.DOCUMENTED
    assert cfg.device_sram_reference_bytes.value == 2_097_152


def test_memory_accountant_snapshot_and_allocation_limits() -> None:
    # 512 runtime + (2 * 64) + ((8 + 10) * 4) + (3 * 24) = 512 + 128 + 72 + 72 = 784
    cfg = MemoryBudgetConfig(total_budget_bytes=900)
    acct = MemoryAccountant(cfg)
    snap = acct.snapshot(living_genome_lengths=[8, 10], total_lineage_nodes=3)

    assert snap.runtime_bytes == 512
    assert snap.organism_metadata_bytes == 128
    assert snap.genome_bytes == 72
    assert snap.lineage_bytes == 72
    assert snap.total_used_bytes == 784
    assert snap.utilization == pytest.approx(784 / 900)

    # Adding a 5-instruction child requires 64 + 5*4 + 24 = 108 bytes -> 784 + 108 = 892 <= 900
    assert acct.can_allocate_child([8, 10], 3, 5) is True
    # Adding an 8-instruction child requires 64 + 8*4 + 24 = 120 bytes -> 784 + 120 = 904 > 900
    assert acct.can_allocate_child([8, 10], 3, 8) is False

    # Growing genome by 29 instructions (116 bytes) fits (784 + 116 = 900); 30 instructions fails
    assert acct.can_grow_genome([8, 10], 3, 29) is True
    assert acct.can_grow_genome([8, 10], 3, 30) is False


def test_memory_constrained_simulation_enforces_budget_and_records_failures() -> None:
    # Tight memory budget: 16 founders (~2464 B) fit; growth quickly hits allocation rejection
    cfg = _baseline_config(
        seed=20261215,
        memory_budget=MemoryBudgetConfig(total_budget_bytes=3072),
    )
    founders = [default_forager_genome(), _exploratory_mutator_genome()]
    sim = Simulation(cfg, founder_genomes=founders)
    summary = sim.run()

    assert summary.memory_budget_bytes == 3072
    assert summary.peak_memory_used_bytes <= 3072
    assert summary.peak_memory_utilization is not None
    assert summary.peak_memory_utilization <= 1.0
    assert summary.total_memory_allocation_failures > 0
    assert summary.total_reproduction_failures_by_reason.get("memory_budget", 0) > 0

    too_small_cfg = _baseline_config(
        seed=20261215,
        memory_budget=MemoryBudgetConfig(total_budget_bytes=2048),
    )
    with pytest.raises(ValueError, match="Memory budget exhausted"):
        Simulation(too_small_cfg, founder_genomes=founders)


def test_memory_budget_prefers_shorter_offspring_over_inserted_longer_offspring() -> None:
    # 1 parent (len=8): 512 runtime + 1*64 + 8*4 + 1*24 = 632 B.
    # Offspring len=8 needs 64 + 32 + 24 = 120 B -> total 752 B (fits budget=752).
    # Offspring len=9 (insertion) needs 64 + 36 + 24 = 124 B -> total 756 B (exceeds 752).
    acct = MemoryAccountant(MemoryBudgetConfig(total_budget_bytes=752))
    assert acct.can_allocate_child([8], 1, 8) is True
    assert acct.can_allocate_child([8], 1, 9) is False

    # Verify interpreter/reproduction actually rejects child when tight budget fails check_child_mem
    env = Environment(EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=4), random.Random(1))
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=1, basal_metabolic_cost=0),
        ReproductionConfig(
            reproduction_energy_threshold=20,
            reproduction_energy_cost=10,
            offspring_initial_energy=10,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
    )
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=make_genome([Instruction(Opcode.REPRODUCE, 0)] + [Instruction(Opcode.NOOP, 0)] * 8),
        energy=25,
        max_energy=40,
        max_lifespan=40,
        x=0,
        y=0,
        age=1,
    )
    env.add_occupant(1, 0, 0)

    # Parent len=9: 512 + 64 + 36 + 24 = 636 B. Child len=9 needs 124 B -> 760 B > 752 B!
    res = interp.execute_organism_tick(
        organism=org,
        env=env,
        rng=random.Random(1),
        tick=0,
        allocate_organism_id=lambda: 2,
        current_population_getter=lambda: 1,
        memory_check=lambda child_len: acct.can_allocate_child([len(org.genome)], 1, child_len),
        on_memory_failure=acct.record_failure,
    )
    assert len(res.spawned_children) == 0
    assert acct.allocation_failures == 1
    assert res.reproduction_failures_by_reason == {"memory_budget": 1}
    expected_e = 25 - INSTRUCTION_SPECS[Opcode.REPRODUCE].energy_cost
    assert org.energy == expected_e  # reproduction_energy_cost (10) not deducted on memory rejection


def test_execution_cost_profile_separates_energy_and_throttles_per_tick() -> None:
    costs = {
        op: TrackedParameter(5 if op == Opcode.NOOP else 1, Provenance.EXPERIMENTAL, "test cost")
        for op in Opcode
    }
    profile = ExecutionCostProfile(
        name="TEST_THROTTLE",
        op_virtual_costs=costs,
        virtual_budget_per_tick=12,
    )
    env_cfg = EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=16)
    rng = random.Random(7)
    env = Environment(env_cfg, rng)
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=profile,
    )
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=make_genome([Instruction(Opcode.NOOP, 0)] * 4),
        energy=50,
        max_energy=60,
        max_lifespan=40,
        x=0,
        y=0,
    )
    env.add_occupant(1, 0, 0)

    res = interp.execute_organism_tick(
        organism=org,
        env=env,
        rng=rng,
        tick=0,
        allocate_organism_id=lambda: 2,
        current_population_getter=lambda: 1,
    )

    assert res.instructions_executed == 2
    assert res.virtual_cost == 10
    assert res.throttled_by_execution_budget is True
    # Energy cost uses INSTRUCTION_SPECS[Opcode.NOOP].energy_cost (1), independent of virtual cost (5)
    expected_energy = 50 - 1 - (2 * INSTRUCTION_SPECS[Opcode.NOOP].energy_cost)
    assert org.energy == expected_energy
    assert org.virtual_cost_total == 10
    assert org.pc == 2


def test_asymmetric_execution_profile_throttles_simulation_deterministically() -> None:
    profile = asymmetric_experimental_execution_profile(virtual_budget_per_tick=18)
    for op, tp in profile.op_virtual_costs.items():
        assert tp.provenance == Provenance.EXPERIMENTAL, op.name

    founders = [default_forager_genome(), _exploratory_mutator_genome()]
    s1 = Simulation(_baseline_config(seed=20261215, execution_profile=profile), founders).run()
    s2 = Simulation(_baseline_config(seed=20261215, execution_profile=profile), founders).run()

    assert s1.total_execution_budget_throttles > 0
    assert s1.execution_budget_per_tick == 18
    assert s1.mean_execution_budget_utilization is not None
    assert 0.0 < s1.mean_execution_budget_utilization <= 1.0
    assert s1.final_population == s2.final_population
    assert s1.total_births == s2.total_births
    assert s1.total_execution_budget_throttles == s2.total_execution_budget_throttles
    assert s1.cumulative_virtual_execution_cost == s2.cumulative_virtual_execution_cost


def test_combined_memory_and_execution_pressure_deterministic() -> None:
    founders = [default_forager_genome(), _exploratory_mutator_genome()]
    cfg1 = _baseline_config(
        seed=1001,
        memory_budget=MemoryBudgetConfig(total_budget_bytes=4096),
        execution_profile=asymmetric_experimental_execution_profile(18),
    )
    cfg2 = _baseline_config(
        seed=1001,
        memory_budget=MemoryBudgetConfig(total_budget_bytes=4096),
        execution_profile=asymmetric_experimental_execution_profile(18),
    )
    s1 = Simulation(cfg1, founders).run()
    s2 = Simulation(cfg2, founders).run()

    assert s1.peak_memory_used_bytes <= 4096
    assert s1.final_population == s2.final_population
    assert s1.total_births == s2.total_births
    assert s1.total_memory_allocation_failures == s2.total_memory_allocation_failures
    assert s1.total_execution_budget_throttles == s2.total_execution_budget_throttles


def test_software_reference_baseline_seed_20261215_invariance() -> None:
    founders = [default_forager_genome(), _exploratory_mutator_genome()]
    default_sum = Simulation(_baseline_config(seed=20261215), founders).run()
    explicit_ref_sum = Simulation(
        _baseline_config(
            seed=20261215,
            memory_budget=MemoryBudgetConfig(total_budget_bytes=None),
            execution_profile=uniform_reference_execution_profile(),
        ),
        founders,
    ).run()

    for summary in (default_sum, explicit_ref_sum):
        assert summary.final_population == 64
        assert summary.total_births == 200
        assert summary.total_deaths == 152
        assert summary.total_mutations == 277
        assert summary.cumulative_virtual_execution_cost == 103033
        assert summary.max_generation_reached == 6
        assert summary.max_lineage_depth == 6
        assert summary.total_resources_consumed == 25160
        assert summary.total_resources_replenished == 23840
        assert summary.total_reproduction_attempts == 5459
        assert summary.total_memory_allocation_failures == 0
        assert summary.total_execution_budget_throttles == 0


def test_throttled_resume_resets_budget_each_tick_and_enforces_basal_cost() -> None:
    profile = asymmetric_experimental_execution_profile(virtual_budget_per_tick=12)
    env = Environment(EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8), random.Random(3))
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(
            reproduction_energy_threshold=20,
            reproduction_energy_cost=10,
            offspring_initial_energy=10,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
        execution_profile=profile,
    )
    # SENSE(3)=4, MOVE(4)=7 -> 11 <= 12; REPRODUCE(0)=10 -> 21 > 12 (throttled at pc=2), HALT(0)=1
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=make_genome(
            [
                Instruction(Opcode.SENSE, 3),
                Instruction(Opcode.MOVE, 4),
                Instruction(Opcode.REPRODUCE, 0),
                Instruction(Opcode.HALT, 0),
            ]
        ),
        energy=40,
        max_energy=60,
        max_lifespan=40,
        x=1,
        y=1,
        age=2,
    )
    env.add_occupant(1, 1, 1)
    next_id = 2

    def alloc() -> int:
        nonlocal next_id
        oid = next_id
        next_id += 1
        return oid

    r0 = interp.execute_organism_tick(org, env, random.Random(3), 0, alloc, lambda: 1)
    assert r0.throttled_by_execution_budget is True
    assert r0.instructions_executed == 2
    assert r0.virtual_cost == 11  # SENSE(4) + MOVE(7)
    assert org.pc == 2  # parked cleanly on REPRODUCE without advancing
    # Energy paid: basal(1) + SENSE(1) + MOVE(2) = 4 -> 36 (no REPRODUCE energy cost)
    assert org.energy == 36
    assert len(r0.spawned_children) == 0

    # Next tick budget resets to 0: REPRODUCE(10) + HALT(1) = 11 <= 12 executes cleanly
    r1 = interp.execute_organism_tick(org, env, random.Random(3), 1, alloc, lambda: 1)
    assert r1.throttled_by_execution_budget is False
    assert r1.instructions_executed == 2
    assert r1.virtual_cost == 11
    assert len(r1.spawned_children) == 1
    assert org.pc == 0  # HALT(0) reset pc

    # Single instruction exceeding budget (REPRODUCE=10 > vbudget=5): no free survival loophole
    stalled = Organism(
        organism_id=99,
        parent_id=None,
        genome=make_genome([Instruction(Opcode.REPRODUCE, 0)]),
        energy=3,
        max_energy=40,
        max_lifespan=40,
        x=0,
        y=0,
    )
    env.add_occupant(99, 0, 0)
    tight = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=asymmetric_experimental_execution_profile(virtual_budget_per_tick=5),
    )
    for t in range(3):
        res = tight.execute_organism_tick(stalled, env, random.Random(1), t, alloc, lambda: 2)
        assert res.instructions_executed == 0
    assert not stalled.alive
    assert stalled.death_cause == "energy_exhausted"


def test_skip_if_before_throttle_preserves_pc_target_without_double_exec() -> None:
    profile = asymmetric_experimental_execution_profile(virtual_budget_per_tick=6)
    env = Environment(EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8), random.Random(5))
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=profile,
    )
    # SKIP_IF(0) [cost 2] jumps over NOOP to pc=2 MOVE(1=East) [cost 7]; 2+7=9 > 6 -> throttle at pc=2
    org = Organism(
        organism_id=1,
        parent_id=None,
        genome=make_genome(
            [
                Instruction(Opcode.SKIP_IF, 0),
                Instruction(Opcode.NOOP, 0),
                Instruction(Opcode.MOVE, 1),
                Instruction(Opcode.WAIT, 0),
            ]
        ),
        energy=30,
        max_energy=60,
        max_lifespan=40,
        x=0,
        y=0,
        r_sense=0,
    )
    env.add_occupant(1, 0, 0)
    r0 = interp.execute_organism_tick(org, env, random.Random(5), 0, lambda: 2, lambda: 1)
    assert r0.throttled_by_execution_budget is True
    assert r0.instructions_executed == 1
    assert org.pc == 2
    assert (org.x, org.y) == (0, 0)
    assert org.energy == 28  # basal(1) + SKIP_IF(1); NO MOVE(2) charged

    # Raise budget to 8 so MOVE(7) + WAIT(1) = 8 runs cleanly next tick without double execution
    interp.execution_profile = asymmetric_experimental_execution_profile(virtual_budget_per_tick=8)
    r1 = interp.execute_organism_tick(org, env, random.Random(5), 1, lambda: 2, lambda: 1)
    assert r1.throttled_by_execution_budget is False
    assert r1.instructions_executed == 2
    assert (org.x, org.y) == (1, 0)
    assert org.pc == 0


def test_failed_memory_allocation_leaves_snapshot_unchanged_and_ids_contiguous() -> None:
    # 2 founders len=1: 512 + 2*64 + 2*4 + 2*24 = 696 B
    # Budget=780 B fits 2 living (696 B), rejects 3rd child needing 64+4+24=92 B (788 > 780)
    acct = MemoryAccountant(MemoryBudgetConfig(total_budget_bytes=780))
    env = Environment(EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8), random.Random(9))
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=1, basal_metabolic_cost=0),
        ReproductionConfig(
            reproduction_energy_threshold=20,
            reproduction_energy_cost=10,
            offspring_initial_energy=10,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
    )
    g = make_genome([Instruction(Opcode.REPRODUCE, 0)])
    o1 = Organism(1, None, g, energy=30, max_energy=40, max_lifespan=40, x=0, y=0, age=2)
    o2 = Organism(2, None, g, energy=30, max_energy=40, max_lifespan=40, x=1, y=0, age=2)
    env.add_occupant(1, 0, 0)
    env.add_occupant(2, 1, 0)

    next_id = 3

    def alloc() -> int:
        nonlocal next_id
        oid = next_id
        next_id += 1
        return oid

    snap_before = acct.snapshot([len(o1.genome), len(o2.genome)], 2)
    for t in range(3):
        res = interp.execute_organism_tick(
            o1,
            env,
            random.Random(9 + t),
            t,
            alloc,
            lambda: 2,
            memory_check=lambda clen: acct.can_allocate_child([len(o1.genome), len(o2.genome)], 2, clen),
            on_memory_failure=acct.record_failure,
        )
        assert len(res.spawned_children) == 0

    snap_after = acct.snapshot([len(o1.genome), len(o2.genome)], 2)
    assert snap_after.total_used_bytes == snap_before.total_used_bytes == 696
    assert acct.allocation_failures == 3
    assert next_id == 3  # no ID burned on repeated memory allocation rejections


def test_transient_intra_tick_memory_peak_captured_before_same_tick_death() -> None:
    # Build a 2-founder simulation where organism 1 reproduces (raising transient memory peak)
    # and in the SAME tick dies on subsequent instruction energy exhaustion, releasing its live bytes
    # before the end-of-tick snapshot.
    cfg = SimulationConfig(
        seed=42,
        ticks=1,
        initial_population=2,
        initial_energy=20,
        max_energy=40,
        max_lifespan=40,
        stop_on_extinction=False,
        environment=EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8),
        interpreter=InterpreterConfig(max_instructions_per_tick=4, basal_metabolic_cost=1),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=15,
            reproduction_energy_cost=14,
            offspring_initial_energy=10,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
        memory_budget=MemoryBudgetConfig(total_budget_bytes=2048),
    )
    # After basal(1) -> energy 19; REPRODUCE(0) cost=1 (leaves 18 >= threshold 15? Wait: threshold checked BEFORE cost!)
    # REPRODUCE energy_cost=1 leaves 18 -> attempt_reproduction sees 18 >= 15 -> deducts 14 -> leaves 4.
    # Remaining MOVE(2) + MOVE(2) exhausts energy=4 to 0 -> organism dies at end of its own turn!
    suicide_reproducer = make_genome(
        [
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.MOVE, 0),
            Instruction(Opcode.MOVE, 0),
            Instruction(Opcode.HALT, 0),
        ]
    )
    sim = Simulation(cfg, founder_genomes=[suicide_reproducer])
    summary = sim.run()
    t0 = summary.tick_history[0]

    # At start: 2 founders len=4 -> 512 + 2*64 + 8*4 + 2*24 = 720 B.
    # Both reproduce and then die in tick 0:
    # Child 1 spawns while o1 & o2 live: 3*64 + 12*4 + 3*24 + 512 = 824 B
    # After o1 dies: 2*64 + 8*4 + 3*24 + 512 = 744 B; then o2 spawns child 2 while o2 & c1 live -> 3 living, 4 lineage = 848 B!
    # End of tick 0: o1 & o2 dead, 2 children alive (len=4), 4 lineage nodes -> 512 + 2*64 + 8*4 + 4*24 = 768 B.
    assert summary.total_births == 2
    assert summary.total_deaths == 2
    assert summary.final_memory_used_bytes == 768
    assert t0.memory_used_bytes == 768
    assert summary.peak_memory_used_bytes == 848
    assert t0.peak_memory_used_bytes_tick == 848
    assert summary.peak_memory_used_bytes > summary.final_memory_used_bytes

    # Verify rejected child allocation never inflates peak_memory_used_bytes
    tight_cfg = SimulationConfig(
        seed=42,
        ticks=1,
        initial_population=2,
        initial_energy=20,
        max_energy=40,
        max_lifespan=40,
        stop_on_extinction=False,
        environment=EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8),
        interpreter=InterpreterConfig(max_instructions_per_tick=4, basal_metabolic_cost=1),
        reproduction=ReproductionConfig(
            reproduction_energy_threshold=15,
            reproduction_energy_cost=14,
            offspring_initial_energy=10,
            min_reproduction_age=0,
            mutation_rate=0.0,
        ),
        memory_budget=MemoryBudgetConfig(total_budget_bytes=720),  # fits 2 founders (720 B), rejects children
    )
    tight_summary = Simulation(tight_cfg, founder_genomes=[suicide_reproducer]).run()
    assert tight_summary.peak_memory_used_bytes == 720
    assert tight_summary.total_memory_allocation_failures >= 1


def test_execution_observability_distinguishes_attempted_executed_throttled_and_energy_rejected() -> None:
    profile = asymmetric_experimental_execution_profile(virtual_budget_per_tick=8)
    env = Environment(EnvironmentConfig(width=4, height=4, cell_capacity=4, max_population=8), random.Random(1))
    interp = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=profile,
    )

    # Case 1: Budget throttle at MOVE (NOOP=1 + GATHER=3 + MOVE=7 -> 4+7=11 > 8)
    org1 = Organism(1, None, make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.GATHER, 0), Instruction(Opcode.MOVE, 0)]), 20, 40, 40, 0, 0)
    env.add_occupant(1, 0, 0)
    r_budget = interp.execute_organism_tick(org1, env, random.Random(1), 0, lambda: 2, lambda: 1)
    assert r_budget.instructions_attempted == 3
    assert r_budget.instructions_executed == 2
    assert r_budget.instructions_blocked_by_budget == 1
    assert r_budget.instructions_rejected_by_energy == 0
    assert r_budget.throttled_instruction_counts == {"MOVE": 1}
    assert r_budget.energy_rejected_instruction_counts == {}
    assert org1.pc == 2  # parked at throttled MOVE
    assert org1.energy == 20 - 1 - 1 - 1  # basal(1) + NOOP(1) + GATHER(1); NO MOVE(2)

    # Case 2: Energy rejection at MOVE (energy=3 -> basal(1)=2 -> NOOP(1)=1 -> MOVE costs 2 > 1 -> rejected!)
    interp_high_budget = Interpreter(
        InterpreterConfig(max_instructions_per_tick=16, basal_metabolic_cost=1),
        ReproductionConfig(),
        execution_profile=asymmetric_experimental_execution_profile(virtual_budget_per_tick=25),
    )
    org2 = Organism(2, None, make_genome([Instruction(Opcode.NOOP, 0), Instruction(Opcode.MOVE, 0)]), 3, 40, 40, 1, 0)
    env.add_occupant(2, 1, 0)
    r_energy = interp_high_budget.execute_organism_tick(org2, env, random.Random(1), 0, lambda: 3, lambda: 2)
    assert r_energy.instructions_attempted == 2
    assert r_energy.instructions_executed == 1
    assert r_energy.instructions_blocked_by_budget == 0
    assert r_energy.instructions_rejected_by_energy == 1
    assert r_energy.throttled_instruction_counts == {}
    assert r_energy.energy_rejected_instruction_counts == {"MOVE": 1}
    assert not org2.alive and org2.death_cause == "energy_exhausted"

    # Case 3: Full-simulation conservation identity across 120 ticks
    sim_summary = Simulation(
        _baseline_config(seed=20261215, execution_profile=asymmetric_experimental_execution_profile(18)),
        [default_forager_genome(), _exploratory_mutator_genome()],
    ).run()
    assert sim_summary.total_instructions_attempted == (
        sim_summary.total_instructions_executed
        + sim_summary.total_instructions_blocked_by_budget
        + sim_summary.total_instructions_rejected_by_energy
    )
    assert sum(sim_summary.cumulative_throttled_instruction_counts.values()) == sim_summary.total_instructions_blocked_by_budget
    assert sim_summary.total_instructions_blocked_by_budget == sim_summary.total_execution_budget_throttles


def test_uniform_capped_execution_profile_throughput_control() -> None:
    prof = uniform_capped_execution_profile(uniform_op_cost=4, virtual_budget_per_tick=18)
    assert prof.virtual_budget_per_tick == 18
    for op in Opcode:
        assert prof.cost_for(op) == 4
        assert prof.op_virtual_costs[op].provenance == Provenance.EXPERIMENTAL

    s1 = Simulation(
        _baseline_config(seed=20261215, execution_profile=prof),
        [default_forager_genome(), _exploratory_mutator_genome()],
    ).run()
    s2 = Simulation(
        _baseline_config(seed=20261215, execution_profile=prof),
        [default_forager_genome(), _exploratory_mutator_genome()],
    ).run()

    assert s1.total_instructions_blocked_by_budget > 0
    assert s1.total_instructions_attempted == (
        s1.total_instructions_executed
        + s1.total_instructions_blocked_by_budget
        + s1.total_instructions_rejected_by_energy
    )
    assert s1.final_population == s2.final_population
    assert s1.total_births == s2.total_births
    assert s1.total_instructions_blocked_by_budget == s2.total_instructions_blocked_by_budget
    assert s1.cumulative_throttled_instruction_counts == s2.cumulative_throttled_instruction_counts
