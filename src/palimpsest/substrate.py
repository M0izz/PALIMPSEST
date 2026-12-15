"""Substrate-pressure abstractions: explicit memory accounting and asymmetric execution budgets.

IMPORTANT:
All modeled byte sizes and execution costs defined here carry explicit provenance
(ASSUMED or EXPERIMENTAL). They are controlled simulation models and MUST NOT be
reported as measured Baochip-1x/Dabao silicon timings or Python interpreter memory usage.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Optional

from .hardware.profiles import Provenance, TrackedParameter
from .instruction_set import INSTRUCTION_SPECS, Opcode


@dataclass(frozen=True)
class MemoryBudgetConfig:
    """Transparent modeled byte-level memory budget for C-struct substrate experiments.

    When `total_budget_bytes` is None, memory-budget allocation enforcement is disabled
    (preserving the baseline SOFTWARE_REFERENCE control behavior).
    """

    total_budget_bytes: Optional[int] = None
    organism_struct_bytes: TrackedParameter = field(
        default_factory=lambda: TrackedParameter(
            64,
            Provenance.ASSUMED,
            "Provisional fixed C struct size for Organism state (IDs, energy, coords, PC, counters)",
        )
    )
    instruction_bytes: TrackedParameter = field(
        default_factory=lambda: TrackedParameter(
            4,
            Provenance.ASSUMED,
            "Provisional 32-bit aligned C Instruction struct (opcode + operand + padding)",
        )
    )
    lineage_node_bytes: TrackedParameter = field(
        default_factory=lambda: TrackedParameter(
            24,
            Provenance.ASSUMED,
            "Provisional fixed C struct size for LineageNode genealogy entry",
        )
    )
    runtime_overhead_bytes: TrackedParameter = field(
        default_factory=lambda: TrackedParameter(
            512,
            Provenance.ASSUMED,
            "Provisional static environment grid & runtime state reserve",
        )
    )
    device_sram_reference_bytes: TrackedParameter = field(
        default_factory=lambda: TrackedParameter(
            2_097_152,
            Provenance.DOCUMENTED,
            "dabao-sdk/bao1x.ld (SRAM LENGTH = 0x200000); upper-bound reference only",
        )
    )

    def __post_init__(self) -> None:
        if self.total_budget_bytes is not None and self.total_budget_bytes < 0:
            raise ValueError("total_budget_bytes must be >= 0 when set")
        for param in (
            self.organism_struct_bytes,
            self.instruction_bytes,
            self.lineage_node_bytes,
            self.runtime_overhead_bytes,
            self.device_sram_reference_bytes,
        ):
            if not isinstance(param, TrackedParameter):
                raise TypeError("MemoryBudgetConfig parameters must be TrackedParameter")
            if not isinstance(param.value, int) or param.value < 0:
                raise ValueError(f"Expected non-negative int for {param}, got {param.value!r}")
        if (
            self.total_budget_bytes is not None
            and self.total_budget_bytes > self.device_sram_reference_bytes.value
        ):
            raise ValueError(
                f"total_budget_bytes ({self.total_budget_bytes}) exceeds documented "
                f"device_sram_reference_bytes ({self.device_sram_reference_bytes.value})"
            )


@dataclass(frozen=True)
class MemorySnapshot:
    """Point-in-time modeled memory breakdown (distinct from host Python memory)."""

    runtime_bytes: int
    organism_metadata_bytes: int
    genome_bytes: int
    lineage_bytes: int
    total_used_bytes: int
    budget_bytes: Optional[int]
    utilization: Optional[float]
    allocation_failures: int


class MemoryAccountant:
    """Tracks modeled memory consumption and rejects allocations exceeding budget."""

    def __init__(self, config: MemoryBudgetConfig) -> None:
        self.config = config
        self.allocation_failures = 0

    def organism_bytes(self, genome_len: int) -> int:
        return self.config.organism_struct_bytes.value + (
            genome_len * self.config.instruction_bytes.value
        )

    def snapshot(
        self,
        living_genome_lengths: list[int],
        total_lineage_nodes: int,
    ) -> MemorySnapshot:
        runtime = self.config.runtime_overhead_bytes.value
        org_meta = len(living_genome_lengths) * self.config.organism_struct_bytes.value
        genome_b = sum(living_genome_lengths) * self.config.instruction_bytes.value
        lineage_b = total_lineage_nodes * self.config.lineage_node_bytes.value
        used = runtime + org_meta + genome_b + lineage_b
        budget = self.config.total_budget_bytes
        util = (used / budget) if (budget is not None and budget > 0) else (1.0 if budget == 0 else None)
        return MemorySnapshot(
            runtime_bytes=runtime,
            organism_metadata_bytes=org_meta,
            genome_bytes=genome_b,
            lineage_bytes=lineage_b,
            total_used_bytes=used,
            budget_bytes=budget,
            utilization=util,
            allocation_failures=self.allocation_failures,
        )

    def can_allocate_child(
        self,
        living_genome_lengths: list[int],
        total_lineage_nodes: int,
        child_genome_len: int,
    ) -> bool:
        """Return True if adding one child (metadata + genome + lineage entry) fits in budget."""
        budget = self.config.total_budget_bytes
        if budget is None:
            return True
        snap = self.snapshot(living_genome_lengths, total_lineage_nodes)
        needed = self.organism_bytes(child_genome_len) + self.config.lineage_node_bytes.value
        return (snap.total_used_bytes + needed) <= budget

    def can_grow_genome(
        self,
        living_genome_lengths: list[int],
        total_lineage_nodes: int,
        extra_instructions: int,
    ) -> bool:
        """Return True if extending an existing genome by `extra_instructions` fits in budget."""
        budget = self.config.total_budget_bytes
        if budget is None or extra_instructions <= 0:
            return True
        snap = self.snapshot(living_genome_lengths, total_lineage_nodes)
        needed = extra_instructions * self.config.instruction_bytes.value
        return (snap.total_used_bytes + needed) <= budget

    def record_failure(self) -> None:
        self.allocation_failures += 1


@dataclass(frozen=True)
class ExecutionCostProfile:
    """Configurable per-opcode virtual execution costs and optional per-tick execution cap.

    Keeps abstract virtual execution cost cleanly separated from metabolic energy_cost.
    """

    name: str
    op_virtual_costs: dict[Opcode, TrackedParameter]
    virtual_budget_per_tick: Optional[int] = None
    provenance_note: str = ""

    def __post_init__(self) -> None:
        if not self.name:
            raise ValueError("ExecutionCostProfile.name must be non-empty")
        for op in Opcode:
            if op not in self.op_virtual_costs:
                raise ValueError(f"ExecutionCostProfile missing opcode {op.name}")
            tp = self.op_virtual_costs[op]
            if not isinstance(tp, TrackedParameter):
                raise TypeError(f"Cost for {op.name} must be TrackedParameter")
            if not isinstance(tp.value, int) or tp.value < 1:
                raise ValueError(f"Virtual cost for {op.name} must be int >= 1, got {tp.value!r}")
        if self.virtual_budget_per_tick is not None and self.virtual_budget_per_tick < 1:
            raise ValueError("virtual_budget_per_tick must be >= 1 when set")

    def cost_for(self, opcode: Opcode) -> int:
        return int(self.op_virtual_costs[opcode].value)


def uniform_reference_execution_profile() -> ExecutionCostProfile:
    """Control execution profile matching M1.1 INSTRUCTION_SPECS virtual costs with no tick cap."""
    return ExecutionCostProfile(
        name="UNIFORM_REFERENCE",
        op_virtual_costs={
            op: TrackedParameter(
                spec.virtual_cost,
                Provenance.ASSUMED,
                f"M1.1 baseline virtual cost for {op.name} (abstract VM unit)",
            )
            for op, spec in INSTRUCTION_SPECS.items()
        },
        virtual_budget_per_tick=None,
        provenance_note="Baseline M1.1 reference costs; not measured hardware cycles.",
    )


def asymmetric_experimental_execution_profile(
    virtual_budget_per_tick: int = 18,
) -> ExecutionCostProfile:
    """Experimental asymmetric execution profile penalizing spatial, reproductive, and mutation ops."""
    raw_costs = {
        Opcode.NOOP: 1,
        Opcode.WAIT: 1,
        Opcode.HALT: 1,
        Opcode.SKIP_IF: 2,
        Opcode.GATHER: 3,
        Opcode.METABOLIZE: 3,
        Opcode.SENSE: 4,
        Opcode.MOVE: 7,
        Opcode.MUTATE: 8,
        Opcode.REPRODUCE: 10,
    }
    return ExecutionCostProfile(
        name="ASYMMETRIC_EXPERIMENTAL",
        op_virtual_costs={
            op: TrackedParameter(
                cost,
                Provenance.EXPERIMENTAL,
                f"M1.2 experimental asymmetric virtual cost for {op.name} (not hardware-measured)",
            )
            for op, cost in raw_costs.items()
        },
        virtual_budget_per_tick=virtual_budget_per_tick,
        provenance_note=(
            "Experimental substrate-pressure hypothesis: sensing, movement, mutation, "
            "and reproduction consume a larger share of a bounded per-tick execution budget."
        ),
    )


def uniform_capped_execution_profile(
    uniform_op_cost: int = 4,
    virtual_budget_per_tick: int = 18,
) -> ExecutionCostProfile:
    """Throughput-limited uniform-cost execution control (Condition E).

    Assigns an identical experimental virtual cost to every opcode under the same
    per-tick virtual execution budget as `asymmetric_experimental_execution_profile`,
    isolating raw throughput capping from relative opcode weighting.
    """
    return ExecutionCostProfile(
        name="UNIFORM_CAPPED",
        op_virtual_costs={
            op: TrackedParameter(
                uniform_op_cost,
                Provenance.EXPERIMENTAL,
                f"M1.2.2 uniform experimental virtual cost ({uniform_op_cost}) for {op.name}",
            )
            for op in Opcode
        },
        virtual_budget_per_tick=virtual_budget_per_tick,
        provenance_note=(
            f"Condition E throughput-matched uniform control: all opcodes cost {uniform_op_cost} "
            f"(matching the 4.0 unweighted mean of ASYMMETRIC_EXPERIMENTAL) with "
            f"virtual_budget_per_tick={virtual_budget_per_tick}."
        ),
    )
