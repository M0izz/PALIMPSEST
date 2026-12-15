"""Tests for virtual instruction set validation, operands, and specs."""

import random

import pytest

from palimpsest.instruction_set import (
    ALL_OPCODES,
    INSTRUCTION_SPECS,
    Instruction,
    InvalidInstructionError,
    Opcode,
    get_spec,
    random_instruction,
    validate_instruction,
)


def test_all_opcodes_have_valid_specs() -> None:
    for op in ALL_OPCODES:
        spec = get_spec(op)
        assert spec.opcode == op
        assert spec.min_operand <= spec.max_operand
        assert spec.energy_cost >= 0
        assert spec.virtual_cost >= 1


def test_instruction_operand_bounds_enforced() -> None:
    for op in ALL_OPCODES:
        spec = INSTRUCTION_SPECS[op]
        inst_min = Instruction(op, spec.min_operand)
        inst_max = Instruction(op, spec.max_operand)
        validate_instruction(inst_min)
        validate_instruction(inst_max)

        with pytest.raises(InvalidInstructionError):
            Instruction(op, spec.min_operand - 1)
        with pytest.raises(InvalidInstructionError):
            Instruction(op, spec.max_operand + 1)


def test_invalid_opcode_and_types_rejected() -> None:
    with pytest.raises(InvalidInstructionError):
        Instruction(99, 0)  # type: ignore[arg-type]
    with pytest.raises(InvalidInstructionError):
        Instruction(True, 0)  # type: ignore[arg-type]
    with pytest.raises(InvalidInstructionError):
        Instruction(Opcode.SENSE, True)  # type: ignore[arg-type]
    with pytest.raises(InvalidInstructionError):
        Instruction(Opcode.SENSE, "1")  # type: ignore[arg-type]
    with pytest.raises(InvalidInstructionError):
        validate_instruction("NOOP(0)")  # type: ignore[arg-type]


def test_random_instruction_always_valid_and_deterministic() -> None:
    rng_a = random.Random(12345)
    rng_b = random.Random(12345)
    seq_a = [random_instruction(rng_a) for _ in range(100)]
    seq_b = [random_instruction(rng_b) for _ in range(100)]
    assert seq_a == seq_b
    for inst in seq_a:
        validate_instruction(inst)
