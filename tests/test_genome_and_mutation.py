"""Tests for genome validation and bounded mutation operators."""

import random

import pytest

from palimpsest.genome import (
    Genome,
    GenomeValidationError,
    default_forager_genome,
    make_genome,
    validate_genome,
)
from palimpsest.instruction_set import Instruction, Opcode
from palimpsest.mutation import apply_self_mutation, mutate_genome


def test_genome_length_validation() -> None:
    g = default_forager_genome()
    validate_genome(g, min_length=1, max_length=64)

    with pytest.raises(GenomeValidationError):
        make_genome([], min_length=1, max_length=16)

    too_long = [Instruction(Opcode.NOOP, 0)] * 17
    with pytest.raises(GenomeValidationError):
        make_genome(too_long, min_length=1, max_length=16)

    with pytest.raises(GenomeValidationError):
        validate_genome(g, min_length=0, max_length=16)

    with pytest.raises(GenomeValidationError):
        validate_genome(g, min_length=10, max_length=5)


def test_malformed_unvalidated_genome_caught() -> None:
    # Construct bypassing make_genome using object.__setattr__ to simulate corruption
    bad_inst = object.__new__(Instruction)
    object.__setattr__(bad_inst, "opcode", 250)
    object.__setattr__(bad_inst, "operand", 0)
    corrupt_genome = Genome(instructions=(bad_inst,))

    with pytest.raises(GenomeValidationError):
        validate_genome(corrupt_genome)


def test_zero_mutation_rate_preserves_genome() -> None:
    rng = random.Random(7)
    g = default_forager_genome()
    out, events = mutate_genome(g, rng=rng, mutation_rate=0.0)
    assert out == g
    assert events == []


def test_invalid_mutation_rate_raises() -> None:
    rng = random.Random(7)
    g = default_forager_genome()
    with pytest.raises(ValueError):
        mutate_genome(g, rng=rng, mutation_rate=-0.1)
    with pytest.raises(ValueError):
        mutate_genome(g, rng=rng, mutation_rate=1.1)


def test_mutation_respects_length_bounds_and_validity_under_heavy_rate() -> None:
    rng = random.Random(999)
    min_len = 3
    max_len = 12
    g = make_genome([Instruction(Opcode.NOOP, 0)] * 3, min_length=min_len, max_length=max_len)

    observed_ops = set()
    for tick in range(500):
        g, events = mutate_genome(
            g,
            rng=rng,
            mutation_rate=0.8,
            min_length=min_len,
            max_length=max_len,
            tick=tick,
            allow_indel=True,
        )
        assert min_len <= len(g) <= max_len
        validate_genome(g, min_length=min_len, max_length=max_len)
        for ev in events:
            observed_ops.add(ev.op_type)
            assert ev.source == "inherited"
            assert ev.tick == tick

    assert {"substitute", "insert", "delete"}.issubset(observed_ops)


def test_self_mutation_modes_produce_valid_recorded_edits() -> None:
    rng = random.Random(42)
    g = default_forager_genome()
    for mode in (0, 1, 2):
        g2, ev = apply_self_mutation(g, rng=rng, mode=mode, pc=1, tick=5)
        validate_genome(g2)
        assert len(g2) == len(g)
        assert ev.source == "self_mutate"
        assert ev.op_type == "substitute"
        assert ev.tick == 5
