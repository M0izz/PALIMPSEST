"""Deterministic PALIMPSEST evolution simulation engine."""

from __future__ import annotations

from dataclasses import dataclass, field
import time
from typing import Sequence

from .environment import Environment, EnvironmentConfig
from .genome import Genome, default_forager_genome, validate_genome
from .hardware.profiles import SOFTWARE_REFERENCE, HardwareProfile, validate_hardware_profile
from .interpreter import Interpreter, InterpreterConfig
from .lineage import LineageTracker
from .metrics import (
    SimulationSummary,
    TickMetrics,
    build_generation_summaries,
    compute_tick_metrics,
)
from .organism import Organism
from .prng import PRNG_MT19937, create_rng, validate_prng_backend
from .reproduction import ReproductionConfig
from .substrate import ExecutionCostProfile, MemoryAccountant, MemoryBudgetConfig, MemorySnapshot


@dataclass
class SimulationConfig:
    """Complete deterministic configuration for a PALIMPSEST simulation run."""

    seed: int = 42
    ticks: int = 100
    initial_population: int = 12
    initial_energy: int = 24
    max_energy: int = 60
    max_lifespan: int = 80
    stop_on_extinction: bool = True
    hardware_profile: HardwareProfile = SOFTWARE_REFERENCE
    environment: EnvironmentConfig = field(default_factory=EnvironmentConfig)
    interpreter: InterpreterConfig = field(default_factory=InterpreterConfig)
    reproduction: ReproductionConfig = field(default_factory=ReproductionConfig)
    memory_budget: MemoryBudgetConfig | None = None
    execution_profile: ExecutionCostProfile | None = None
    prng_backend: str = PRNG_MT19937

    def __post_init__(self) -> None:
        validate_hardware_profile(self.hardware_profile)
        validate_prng_backend(self.prng_backend)
        if self.ticks < 0:
            raise ValueError("ticks must be >= 0")
        if self.initial_population < 0:
            raise ValueError("initial_population must be >= 0")
        if self.initial_population > self.environment.max_population:
            raise ValueError(
                f"initial_population ({self.initial_population}) exceeds "
                f"environment.max_population ({self.environment.max_population})"
            )
        if self.initial_energy < 1 or self.max_energy < self.initial_energy:
            raise ValueError("Invalid initial_energy / max_energy bounds")
        if self.max_lifespan < 1:
            raise ValueError("max_lifespan must be >= 1")


class Simulation:
    """Runs an artificial ecology of executable-genome organisms under a fixed seed."""

    def __init__(
        self,
        config: SimulationConfig,
        founder_genomes: Sequence[Genome] | None = None,
    ) -> None:
        self.config = config
        self.rng = create_rng(config.seed, config.prng_backend)
        self.env = Environment(config.environment, self.rng)
        self.memory_accountant = MemoryAccountant(config.memory_budget or MemoryBudgetConfig())
        self.execution_profile = config.execution_profile
        self.interpreter = Interpreter(
            config.interpreter,
            config.reproduction,
            execution_profile=config.execution_profile,
        )
        self.lineage = LineageTracker()

        self._next_organism_id = 1
        self.organisms: list[Organism] = []
        self.living: list[Organism] = []
        self.tick_history: list[TickMetrics] = []
        self.cumulative_virtual_cost = 0
        self.cumulative_instruction_counts: dict[str, int] = {}
        self.total_births = 0
        self.total_deaths = 0
        self.peak_population = 0
        self.extinct_at_tick: int | None = None
        self.current_tick = 0
        self.total_execution_throttles = 0
        self.total_instructions_attempted = 0
        self.total_instructions_executed = 0
        self.total_instructions_blocked_by_budget = 0
        self.total_instructions_rejected_by_energy = 0
        self.cumulative_throttled_instruction_counts: dict[str, int] = {}
        self.cumulative_energy_rejected_instruction_counts: dict[str, int] = {}
        self.total_reproduction_attempts = 0
        self.total_reproduction_failures_by_reason: dict[str, int] = {}
        self.peak_memory_used_bytes = 0
        self.final_memory_used_bytes = 0
        self.peak_memory_utilization: float | None = None

        templates = list(founder_genomes) if founder_genomes else [default_forager_genome()]
        for g in templates:
            validate_genome(
                g,
                min_length=config.interpreter.min_genome_length,
                max_length=config.interpreter.max_genome_length,
            )

        self._spawn_founders(templates)
        init_mem = self._snapshot_memory()
        self._record_memory_peak(init_mem)
        self.final_memory_used_bytes = init_mem.total_used_bytes

    def _record_memory_peak(self, snap: MemorySnapshot) -> None:
        self.peak_memory_used_bytes = max(self.peak_memory_used_bytes, snap.total_used_bytes)
        if snap.utilization is not None:
            if self.peak_memory_utilization is None:
                self.peak_memory_utilization = snap.utilization
            else:
                self.peak_memory_utilization = max(self.peak_memory_utilization, snap.utilization)

    def _snapshot_memory(self, extra_children: Sequence[Organism] = ()) -> MemorySnapshot:
        living_lengths = [len(o.genome) for o in self.living if o.alive] + [
            len(c.genome) for c in extra_children if c.alive
        ]
        return self.memory_accountant.snapshot(living_lengths, len(self.organisms))

    def _allocate_id(self) -> int:
        oid = self._next_organism_id
        self._next_organism_id += 1
        return oid

    def _find_open_cell(self) -> tuple[int, int] | None:
        coords = [
            (x, y)
            for y in range(self.env.config.height)
            for x in range(self.env.config.width)
            if self.env.can_place(x, y)
        ]
        if not coords:
            return None
        return self.rng.choice(coords)

    def _spawn_founders(self, templates: list[Genome]) -> None:
        for idx in range(self.config.initial_population):
            pos = self._find_open_cell()
            if pos is None:
                raise ValueError(
                    "Environment capacity exhausted while placing initial founders"
                )
            genome = templates[idx % len(templates)]
            if self.memory_accountant.config.total_budget_bytes is not None:
                living_lens = [len(o.genome) for o in self.living]
                if not self.memory_accountant.can_allocate_child(
                    living_lens, len(self.organisms), len(genome)
                ):
                    self.memory_accountant.record_failure()
                    raise ValueError(
                        "Memory budget exhausted while placing initial founders"
                    )
            oid = self._allocate_id()
            gx, gy = pos
            org = Organism(
                organism_id=oid,
                parent_id=None,
                genome=genome,
                energy=self.config.initial_energy,
                max_energy=self.config.max_energy,
                max_lifespan=self.config.max_lifespan,
                x=gx,
                y=gy,
                generation=0,
                birth_tick=0,
            )
            self.env.add_occupant(oid, gx, gy)
            self.organisms.append(org)
            self.living.append(org)
            self.lineage.record_organism(org)
            self._record_memory_peak(self._snapshot_memory())
        self.peak_population = len(self.living)

    def step(self) -> TickMetrics:
        """Advance the entire simulation by exactly one deterministic timestep."""
        t_start = time.perf_counter()
        tick = self.current_tick

        consumed_before = self.env.total_resources_consumed
        replenished_this_tick = self.env.replenish()

        # Deterministic turn order shuffled by seeded RNG
        turn_order = list(self.living)
        self.rng.shuffle(turn_order)

        tick_births = 0
        deaths_energy = 0
        deaths_lifespan = 0
        tick_virtual_cost = 0
        tick_insn_counts: dict[str, int] = {}
        tick_throttles = 0
        tick_attempted = 0
        tick_executed = 0
        tick_blocked = 0
        tick_rejected_energy = 0
        tick_throttled_counts: dict[str, int] = {}
        tick_rejected_counts: dict[str, int] = {}
        tick_repro_failures: dict[str, int] = {}
        new_children: list[Organism] = []
        tick_peak_mem = self._snapshot_memory().total_used_bytes

        def current_pop() -> int:
            return len(self.living) + len(new_children)

        use_mem_limit = self.memory_accountant.config.total_budget_bytes is not None

        def check_child_mem(child_len: int) -> bool:
            living_lens = [len(o.genome) for o in self.living if o.alive] + [
                len(c.genome) for c in new_children
            ]
            return self.memory_accountant.can_allocate_child(
                living_lens, len(self.organisms), child_len
            )

        def check_growth_mem(old_len: int, new_len: int) -> bool:
            living_lens = [len(o.genome) for o in self.living if o.alive] + [
                len(c.genome) for c in new_children
            ]
            return self.memory_accountant.can_grow_genome(
                living_lens, len(self.organisms), new_len - old_len
            )

        def record_child_allocated(child_len: int) -> None:
            nonlocal tick_peak_mem
            living_lens = (
                [len(o.genome) for o in self.living if o.alive]
                + [len(c.genome) for c in new_children]
                + [child_len]
            )
            snap = self.memory_accountant.snapshot(living_lens, len(self.organisms) + 1)
            tick_peak_mem = max(tick_peak_mem, snap.total_used_bytes)
            self._record_memory_peak(snap)

        for org in turn_order:
            if not org.alive:
                continue
            res = self.interpreter.execute_organism_tick(
                organism=org,
                env=self.env,
                rng=self.rng,
                tick=tick,
                allocate_organism_id=self._allocate_id,
                current_population_getter=current_pop,
                memory_check=check_child_mem if use_mem_limit else None,
                genome_growth_check=check_growth_mem if use_mem_limit else None,
                on_memory_failure=self.memory_accountant.record_failure if use_mem_limit else None,
                on_memory_allocated=record_child_allocated,
            )
            tick_virtual_cost += res.virtual_cost
            tick_attempted += res.instructions_attempted
            tick_executed += res.instructions_executed
            tick_blocked += res.instructions_blocked_by_budget
            tick_rejected_energy += res.instructions_rejected_by_energy
            if res.throttled_by_execution_budget:
                tick_throttles += 1
            for op_name, cnt in res.throttled_instruction_counts.items():
                tick_throttled_counts[op_name] = tick_throttled_counts.get(op_name, 0) + cnt
                self.cumulative_throttled_instruction_counts[op_name] = (
                    self.cumulative_throttled_instruction_counts.get(op_name, 0) + cnt
                )
            for op_name, cnt in res.energy_rejected_instruction_counts.items():
                tick_rejected_counts[op_name] = tick_rejected_counts.get(op_name, 0) + cnt
                self.cumulative_energy_rejected_instruction_counts[op_name] = (
                    self.cumulative_energy_rejected_instruction_counts.get(op_name, 0) + cnt
                )
            for reason, cnt in res.reproduction_failures_by_reason.items():
                tick_repro_failures[reason] = tick_repro_failures.get(reason, 0) + cnt
                self.total_reproduction_failures_by_reason[reason] = (
                    self.total_reproduction_failures_by_reason.get(reason, 0) + cnt
                )
            for k, v in res.instruction_counts.items():
                tick_insn_counts[k] = tick_insn_counts.get(k, 0) + v
                self.cumulative_instruction_counts[k] = (
                    self.cumulative_instruction_counts.get(k, 0) + v
                )

            for child in res.spawned_children:
                new_children.append(child)
                self.organisms.append(child)
                self.lineage.record_organism(child)
                tick_births += 1
                spawn_snap = self._snapshot_memory(extra_children=new_children)
                tick_peak_mem = max(tick_peak_mem, spawn_snap.total_used_bytes)
                self._record_memory_peak(spawn_snap)

            if not org.alive:
                self.env.remove_occupant(org.organism_id, org.x, org.y)
                self.lineage.record_death(org)
                if org.death_cause == "lifespan_reached":
                    deaths_lifespan += 1
                else:
                    deaths_energy += 1

        self.living = [o for o in self.living if o.alive] + new_children
        self.total_births += tick_births
        self.total_deaths += deaths_energy + deaths_lifespan
        self.peak_population = max(self.peak_population, len(self.living))
        self.cumulative_virtual_cost += tick_virtual_cost
        self.total_execution_throttles += tick_throttles
        self.total_instructions_attempted += tick_attempted
        self.total_instructions_executed += tick_executed
        self.total_instructions_blocked_by_budget += tick_blocked
        self.total_instructions_rejected_by_energy += tick_rejected_energy
        tick_repro_attempts = tick_births + sum(tick_repro_failures.values())
        self.total_reproduction_attempts += tick_repro_attempts

        mem_snap = self._snapshot_memory()
        self.final_memory_used_bytes = mem_snap.total_used_bytes
        tick_peak_mem = max(tick_peak_mem, mem_snap.total_used_bytes)
        self._record_memory_peak(mem_snap)

        exec_budget = (
            self.execution_profile.virtual_budget_per_tick
            if self.execution_profile is not None
            else None
        )
        executing_count = len(turn_order)
        if exec_budget is not None:
            exec_util = (
                tick_virtual_cost / (executing_count * exec_budget)
                if executing_count > 0 and exec_budget > 0
                else 0.0
            )
        else:
            exec_util = None
        mean_vcost_org = tick_virtual_cost / executing_count if executing_count > 0 else 0.0

        if len(self.living) == 0 and self.extinct_at_tick is None:
            self.extinct_at_tick = tick

        wall_ms = (time.perf_counter() - t_start) * 1000.0
        consumed_tick = self.env.total_resources_consumed - consumed_before

        metrics = compute_tick_metrics(
            tick=tick,
            living=self.living,
            all_organisms=self.organisms,
            births=tick_births,
            deaths_energy=deaths_energy,
            deaths_lifespan=deaths_lifespan,
            instruction_counts=tick_insn_counts,
            tick_virtual_cost=tick_virtual_cost,
            cumulative_virtual_cost=self.cumulative_virtual_cost,
            max_lineage_depth=self.lineage.max_lineage_depth(),
            resources_consumed_tick=consumed_tick,
            resources_replenished_tick=replenished_this_tick,
            total_env_resources=self.env.total_resources(),
            measured_wall_time_ms=wall_ms,
            memory_used_bytes=mem_snap.total_used_bytes,
            peak_memory_used_bytes_tick=tick_peak_mem,
            memory_budget_bytes=mem_snap.budget_bytes,
            memory_utilization=mem_snap.utilization,
            memory_allocation_failures_cumulative=mem_snap.allocation_failures,
            execution_budget_per_tick=exec_budget,
            execution_budget_utilization=exec_util,
            execution_budget_throttles_tick=tick_throttles,
            instructions_attempted_tick=tick_attempted,
            instructions_executed_tick=tick_executed,
            instructions_blocked_by_budget_tick=tick_blocked,
            instructions_rejected_by_energy_tick=tick_rejected_energy,
            throttled_instruction_counts_tick=tick_throttled_counts,
            energy_rejected_instruction_counts_tick=tick_rejected_counts,
            mean_virtual_cost_per_organism=mean_vcost_org,
            reproduction_attempts_tick=tick_repro_attempts,
            reproduction_successes_tick=tick_births,
            reproduction_failures_by_reason_tick=tick_repro_failures,
        )
        self.tick_history.append(metrics)
        self.current_tick += 1
        return metrics

    def run(self, ticks: int | None = None) -> SimulationSummary:
        """Run for `ticks` timesteps (or config.ticks), stopping early on extinction if configured."""
        target = self.config.ticks if ticks is None else ticks
        t0 = time.perf_counter()
        executed = 0

        for _ in range(target):
            if self.config.stop_on_extinction and len(self.living) == 0:
                break
            self.step()
            executed += 1
            if self.config.stop_on_extinction and len(self.living) == 0:
                break

        total_wall_ms = (time.perf_counter() - t0) * 1000.0
        pop_per_gen, gen_summaries = build_generation_summaries(self.organisms)
        total_mutations = sum(len(o.mutation_history) for o in self.organisms)
        max_gen = max((o.generation for o in self.organisms), default=0)

        exec_utils = [
            m.execution_budget_utilization
            for m in self.tick_history
            if m.execution_budget_utilization is not None
        ]
        mean_exec_util = sum(exec_utils) / len(exec_utils) if exec_utils else None
        vcost_ticks = [m.mean_virtual_cost_per_organism for m in self.tick_history]
        mean_vcost_org_tick = sum(vcost_ticks) / len(vcost_ticks) if vcost_ticks else 0.0
        mean_vcost_lifetime = (
            sum(o.virtual_cost_total for o in self.organisms) / len(self.organisms)
            if self.organisms
            else 0.0
        )

        return SimulationSummary(
            seed=self.config.seed,
            profile_name=self.config.hardware_profile.name,
            ticks_requested=target,
            ticks_executed=executed,
            extinct_at_tick=self.extinct_at_tick,
            final_population=len(self.living),
            total_births=self.total_births,
            total_deaths=self.total_deaths,
            total_mutations=total_mutations,
            peak_population=self.peak_population,
            max_generation_reached=max_gen,
            max_lineage_depth=self.lineage.max_lineage_depth(),
            cumulative_virtual_execution_cost=self.cumulative_virtual_cost,
            prng_backend=self.config.prng_backend,
            cumulative_instruction_counts=dict(sorted(self.cumulative_instruction_counts.items())),
            total_resources_consumed=self.env.total_resources_consumed,
            total_resources_replenished=self.env.total_resources_replenished,
            total_measured_wall_time_ms=total_wall_ms,
            population_per_generation=pop_per_gen,
            generation_summaries=gen_summaries,
            tick_history=list(self.tick_history),
            memory_budget_bytes=self.memory_accountant.config.total_budget_bytes,
            peak_memory_used_bytes=self.peak_memory_used_bytes,
            final_memory_used_bytes=self.final_memory_used_bytes,
            peak_memory_utilization=self.peak_memory_utilization,
            total_memory_allocation_failures=self.memory_accountant.allocation_failures,
            execution_profile_name=(
                self.execution_profile.name
                if self.execution_profile is not None
                else "UNIFORM_REFERENCE"
            ),
            execution_budget_per_tick=(
                self.execution_profile.virtual_budget_per_tick
                if self.execution_profile is not None
                else None
            ),
            total_execution_budget_throttles=self.total_execution_throttles,
            total_instructions_attempted=self.total_instructions_attempted,
            total_instructions_executed=self.total_instructions_executed,
            total_instructions_blocked_by_budget=self.total_instructions_blocked_by_budget,
            total_instructions_rejected_by_energy=self.total_instructions_rejected_by_energy,
            cumulative_throttled_instruction_counts=dict(
                sorted(self.cumulative_throttled_instruction_counts.items())
            ),
            cumulative_energy_rejected_instruction_counts=dict(
                sorted(self.cumulative_energy_rejected_instruction_counts.items())
            ),
            mean_execution_budget_utilization=mean_exec_util,
            mean_virtual_cost_per_organism_tick=mean_vcost_org_tick,
            mean_virtual_cost_per_organism_lifetime=mean_vcost_lifetime,
            total_reproduction_attempts=self.total_reproduction_attempts,
            total_reproduction_failures_by_reason=dict(
                sorted(self.total_reproduction_failures_by_reason.items())
            ),
        )
