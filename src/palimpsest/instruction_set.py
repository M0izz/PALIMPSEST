"""Bounded, C-portable virtual instruction set for PALIMPSEST organisms."""

from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum


class InvalidInstructionError(ValueError):
    """Raised when an instruction has an unknown opcode or out-of-range operand."""


class Opcode(IntEnum):
    """Fixed integer opcodes suitable for 1-byte representation in future C ports."""

    NOOP = 0
    SENSE = 1
    MOVE = 2
    GATHER = 3
    METABOLIZE = 4
    REPRODUCE = 5
    MUTATE = 6
    SKIP_IF = 7
    WAIT = 8
    HALT = 9


@dataclass(frozen=True)
class InstructionSpec:
    """Static definition of an opcode's valid operands and deterministic costs."""

    opcode: Opcode
    name: str
    min_operand: int
    max_operand: int
    energy_cost: int
    virtual_cost: int
    description: str


INSTRUCTION_SPECS: dict[Opcode, InstructionSpec] = {
    Opcode.NOOP: InstructionSpec(
        opcode=Opcode.NOOP,
        name="NOOP",
        min_operand=0,
        max_operand=0,
        energy_cost=1,
        virtual_cost=1,
        description="No operation; consumes 1 instruction slot.",
    ),
    Opcode.SENSE: InstructionSpec(
        opcode=Opcode.SENSE,
        name="SENSE",
        min_operand=0,
        max_operand=3,
        energy_cost=1,
        virtual_cost=2,
        description=(
            "Observe environment into r_sense: 0=local resources, "
            "1=local occupants, 2=best neighbor dir (0..3 or 4=stay), 3=own energy."
        ),
    ),
    Opcode.MOVE: InstructionSpec(
        opcode=Opcode.MOVE,
        name="MOVE",
        min_operand=0,
        max_operand=4,
        energy_cost=2,
        virtual_cost=3,
        description="Move 1 cell: 0=N, 1=E, 2=S, 3=W, 4=direction in r_sense (stay if >=4).",
    ),
    Opcode.GATHER: InstructionSpec(
        opcode=Opcode.GATHER,
        name="GATHER",
        min_operand=0,
        max_operand=16,
        energy_cost=1,
        virtual_cost=2,
        description="Acquire up to operand (0=env gather limit) resources from current cell.",
    ),
    Opcode.METABOLIZE: InstructionSpec(
        opcode=Opcode.METABOLIZE,
        name="METABOLIZE",
        min_operand=0,
        max_operand=16,
        energy_cost=1,
        virtual_cost=2,
        description="Convert up to operand (0=all) stored resources into usable energy.",
    ),
    Opcode.REPRODUCE: InstructionSpec(
        opcode=Opcode.REPRODUCE,
        name="REPRODUCE",
        min_operand=0,
        max_operand=1,
        energy_cost=1,
        virtual_cost=5,
        description="Attempt asexual reproduction: 0=prefer same cell, 1=prefer adjacent cell.",
    ),
    Opcode.MUTATE: InstructionSpec(
        opcode=Opcode.MUTATE,
        name="MUTATE",
        min_operand=0,
        max_operand=2,
        energy_cost=2,
        virtual_cost=4,
        description="Modify an inherited instruction: 0=random sub, 1=operand tweak, 2=next slot sub.",
    ),
    Opcode.SKIP_IF: InstructionSpec(
        opcode=Opcode.SKIP_IF,
        name="SKIP_IF",
        min_operand=0,
        max_operand=3,
        energy_cost=1,
        virtual_cost=1,
        description=(
            "Skip next instruction if condition holds: 0=(r_sense==0), "
            "1=(r_sense>0), 2=(stored_resources==0), 3=(energy>=repro_threshold)."
        ),
    ),
    Opcode.WAIT: InstructionSpec(
        opcode=Opcode.WAIT,
        name="WAIT",
        min_operand=0,
        max_operand=4,
        energy_cost=0,
        virtual_cost=1,
        description="Yield remaining execution slots for this timestep and advance PC.",
    ),
    Opcode.HALT: InstructionSpec(
        opcode=Opcode.HALT,
        name="HALT",
        min_operand=0,
        max_operand=1,
        energy_cost=0,
        virtual_cost=1,
        description="Stop execution: 0=end current timestep & reset PC=0; 1=permanently halt.",
    ),
}

ALL_OPCODES: tuple[Opcode, ...] = tuple(Opcode)


@dataclass(frozen=True)
class Instruction:
    """Immutable virtual instruction (opcode + integer operand)."""

    opcode: Opcode
    operand: int = 0

    def __post_init__(self) -> None:
        validate_instruction(self)

    def signature(self) -> str:
        return f"{self.opcode.name}({self.operand})"


def get_spec(opcode: Opcode) -> InstructionSpec:
    """Return the InstructionSpec for a valid Opcode."""
    try:
        op = Opcode(opcode)
    except ValueError as exc:
        raise InvalidInstructionError(f"Unknown opcode: {opcode!r}") from exc
    return INSTRUCTION_SPECS[op]


def validate_instruction(instruction: Instruction) -> None:
    """Validate that an Instruction has a supported Opcode and in-bounds integer operand."""
    if not isinstance(instruction, Instruction):
        raise InvalidInstructionError(f"Expected Instruction, got {type(instruction).__name__}")
    if isinstance(instruction.opcode, bool) or not isinstance(instruction.opcode, int):
        raise InvalidInstructionError(f"Invalid opcode type: {instruction.opcode!r}")
    if isinstance(instruction.operand, bool) or not isinstance(instruction.operand, int):
        raise InvalidInstructionError(f"Invalid operand type: {instruction.operand!r}")
    spec = get_spec(instruction.opcode)
    if not (spec.min_operand <= instruction.operand <= spec.max_operand):
        raise InvalidInstructionError(
            f"Operand {instruction.operand} out of range [{spec.min_operand}, {spec.max_operand}] "
            f"for opcode {spec.name}"
        )


def random_instruction(rng: object, allowed_opcodes: tuple[Opcode, ...] = ALL_OPCODES) -> Instruction:
    """Sample a guaranteed-valid Instruction using a random.Random-compatible RNG."""
    op = rng.choice(allowed_opcodes)  # type: ignore[attr-defined]
    spec = INSTRUCTION_SPECS[op]
    operand = rng.randint(spec.min_operand, spec.max_operand)  # type: ignore[attr-defined]
    return Instruction(opcode=op, operand=operand)
