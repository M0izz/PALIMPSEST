"""PALIMPSEST: Reference evolution engine for Milestone 1.1."""

from .environment import Environment, EnvironmentConfig
from .genome import Genome, GenomeValidationError, default_forager_genome, make_genome, validate_genome
from .hardware.profiles import (
    DABAO_A0_MODEL,
    SOFTWARE_REFERENCE,
    HardwareProfile,
    Provenance,
    TrackedParameter,
    validate_hardware_profile,
)
from .instruction_set import (
    INSTRUCTION_SPECS,
    Instruction,
    InstructionSpec,
    InvalidInstructionError,
    Opcode,
    validate_instruction,
)
from .interpreter import Interpreter, InterpreterConfig
from .lineage import LineageNode, LineageTracker
from .metrics import GenerationSummary, SimulationSummary, TickMetrics
from .mutation import apply_self_mutation, mutate_genome
from .organism import MutationEvent, Organism
from .prng import (
    PRNG_MT19937,
    PRNG_PCG32_V1,
    SUPPORTED_PRNG_BACKENDS,
    Pcg32Random,
    create_rng,
    validate_prng_backend,
)
from .reproduction import ReproductionConfig, attempt_reproduction
from .simulation import Simulation, SimulationConfig
from .substrate import (
    ExecutionCostProfile,
    MemoryAccountant,
    MemoryBudgetConfig,
    MemorySnapshot,
    asymmetric_experimental_execution_profile,
    uniform_capped_execution_profile,
    uniform_reference_execution_profile,
)

__all__ = [
    "DABAO_A0_MODEL",
    "Environment",
    "EnvironmentConfig",
    "ExecutionCostProfile",
    "GenerationSummary",
    "Genome",
    "GenomeValidationError",
    "HardwareProfile",
    "INSTRUCTION_SPECS",
    "Instruction",
    "InstructionSpec",
    "Interpreter",
    "InterpreterConfig",
    "InvalidInstructionError",
    "LineageNode",
    "LineageTracker",
    "MemoryAccountant",
    "MemoryBudgetConfig",
    "MemorySnapshot",
    "MutationEvent",
    "Opcode",
    "Organism",
    "PRNG_MT19937",
    "PRNG_PCG32_V1",
    "Pcg32Random",
    "Provenance",
    "ReproductionConfig",
    "SOFTWARE_REFERENCE",
    "SUPPORTED_PRNG_BACKENDS",
    "Simulation",
    "SimulationConfig",
    "SimulationSummary",
    "TickMetrics",
    "TrackedParameter",
    "apply_self_mutation",
    "asymmetric_experimental_execution_profile",
    "attempt_reproduction",
    "create_rng",
    "default_forager_genome",
    "make_genome",
    "mutate_genome",
    "uniform_capped_execution_profile",
    "uniform_reference_execution_profile",
    "validate_genome",
    "validate_hardware_profile",
    "validate_instruction",
    "validate_prng_backend",
]
