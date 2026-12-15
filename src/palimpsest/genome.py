"""Genome representation and strict bounds validation."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable

from .instruction_set import Instruction, InvalidInstructionError, Opcode, validate_instruction


DEFAULT_MIN_GENOME_LENGTH = 1
DEFAULT_MAX_GENOME_LENGTH = 64


class GenomeValidationError(ValueError):
    """Raised when a genome violates length bounds or contains invalid instructions."""


@dataclass(frozen=True)
class Genome:
    """Immutable sequence of validated Instructions."""

    instructions: tuple[Instruction, ...]

    def __len__(self) -> int:
        return len(self.instructions)

    def __getitem__(self, index: int) -> Instruction:
        return self.instructions[index]

    def __iter__(self):
        return iter(self.instructions)

    def signature(self) -> str:
        """Compact canonical string representation for diversity tracking."""
        return ";".join(inst.signature() for inst in self.instructions)


def make_genome(
    instructions: Iterable[Instruction],
    min_length: int = DEFAULT_MIN_GENOME_LENGTH,
    max_length: int = DEFAULT_MAX_GENOME_LENGTH,
) -> Genome:
    """Build and strictly validate a Genome against length and operand rules."""
    seq = tuple(instructions)
    validate_genome(seq, min_length=min_length, max_length=max_length)
    return Genome(instructions=seq)


def validate_genome(
    genome: Genome | Iterable[Instruction],
    min_length: int = DEFAULT_MIN_GENOME_LENGTH,
    max_length: int = DEFAULT_MAX_GENOME_LENGTH,
) -> None:
    """Validate genome length bounds and every constituent instruction."""
    if min_length < 1:
        raise GenomeValidationError(f"min_length must be >= 1, got {min_length}")
    if max_length < min_length:
        raise GenomeValidationError(
            f"max_length ({max_length}) must be >= min_length ({min_length})"
        )

    seq = genome.instructions if isinstance(genome, Genome) else tuple(genome)
    if not (min_length <= len(seq) <= max_length):
        raise GenomeValidationError(
            f"Genome length {len(seq)} outside permitted bounds [{min_length}, {max_length}]"
        )
    for idx, inst in enumerate(seq):
        try:
            validate_instruction(inst)
        except InvalidInstructionError as exc:
            raise GenomeValidationError(f"Invalid instruction at index {idx}: {exc}") from exc


def default_forager_genome() -> Genome:
    """Small hand-authored baseline genome that senses, moves, gathers, metabolizes, and reproduces.

    Program flow:
      0: SENSE(2)      -> r_sense = best neighbor direction (0..3) or 4 if current cell >= neighbors
      1: MOVE(4)       -> move in r_sense direction if < 4, else stay
      2: GATHER(0)     -> gather up to env limit from current cell
      3: METABOLIZE(0) -> convert all stored resources into energy
      4: SKIP_IF(3)    -> skip next instruction if energy >= reproduction threshold
      5: HALT(0)       -> end tick & reset PC=0 (keep foraging next tick)
      6: REPRODUCE(0)  -> attempt asexual reproduction
      7: HALT(0)       -> end tick & reset PC=0
    """
    return make_genome(
        [
            Instruction(Opcode.SENSE, 2),
            Instruction(Opcode.MOVE, 4),
            Instruction(Opcode.GATHER, 0),
            Instruction(Opcode.METABOLIZE, 0),
            Instruction(Opcode.SKIP_IF, 3),
            Instruction(Opcode.HALT, 0),
            Instruction(Opcode.REPRODUCE, 0),
            Instruction(Opcode.HALT, 0),
        ]
    )
