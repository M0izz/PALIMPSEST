"""Bounded genome mutation operators (substitution, insertion, deletion)."""

from __future__ import annotations

import random

from .genome import (
    DEFAULT_MAX_GENOME_LENGTH,
    DEFAULT_MIN_GENOME_LENGTH,
    Genome,
    make_genome,
)
from .instruction_set import (
    INSTRUCTION_SPECS,
    Instruction,
    random_instruction,
)
from .organism import MutationEvent


def _mutate_substitute(
    seq: list[Instruction],
    rng: random.Random,
    tick: int,
    source: str,
    index: int | None = None,
) -> MutationEvent:
    idx = rng.randrange(len(seq)) if index is None else (index % len(seq))
    old_inst = seq[idx]
    new_inst = random_instruction(rng)
    # Try once more to produce a distinct instruction when possible
    if new_inst == old_inst:
        new_inst = random_instruction(rng)
    seq[idx] = new_inst
    return MutationEvent(
        tick=tick,
        source=source,
        op_type="substitute",
        index=idx,
        old_instruction=old_inst,
        new_instruction=new_inst,
    )


def _mutate_operand_tweak(
    seq: list[Instruction],
    rng: random.Random,
    tick: int,
    source: str,
) -> MutationEvent:
    idx = rng.randrange(len(seq))
    old_inst = seq[idx]
    spec = INSTRUCTION_SPECS[old_inst.opcode]
    if spec.min_operand == spec.max_operand:
        return _mutate_substitute(seq, rng, tick, source, index=idx)
    delta = rng.choice((-1, 1))
    span = spec.max_operand - spec.min_operand + 1
    new_op = spec.min_operand + ((old_inst.operand - spec.min_operand + delta) % span)
    new_inst = Instruction(opcode=old_inst.opcode, operand=new_op)
    seq[idx] = new_inst
    return MutationEvent(
        tick=tick,
        source=source,
        op_type="substitute",
        index=idx,
        old_instruction=old_inst,
        new_instruction=new_inst,
    )


def _prob_hit(rng: object, rate: float) -> bool:
    """Route Bernoulli probability through PCG32 Q0.32 threshold when supported, else random.Random."""
    bernoulli = getattr(rng, "bernoulli", None)
    if bernoulli is not None:
        return bool(bernoulli(rate))
    return rng.random() < rate  # type: ignore[attr-defined]


def mutate_genome(
    genome: Genome,
    rng: object,
    mutation_rate: float,
    min_length: int = DEFAULT_MIN_GENOME_LENGTH,
    max_length: int = DEFAULT_MAX_GENOME_LENGTH,
    tick: int = 0,
    source: str = "inherited",
    allow_indel: bool = True,
) -> tuple[Genome, list[MutationEvent]]:
    """Apply probabilistic substitution, insertion, and deletion while enforcing length bounds."""
    if not (0.0 <= mutation_rate <= 1.0):
        raise ValueError(f"mutation_rate must be in [0.0, 1.0], got {mutation_rate}")
    if mutation_rate == 0.0:
        return genome, []

    seq = list(genome.instructions)
    events: list[MutationEvent] = []

    # Per-locus point substitution pass
    for idx in range(len(seq)):
        if _prob_hit(rng, mutation_rate):
            events.append(_mutate_substitute(seq, rng, tick, source, index=idx))

    if allow_indel:
        # Insertion event (strictly respects max_length)
        if len(seq) < max_length and _prob_hit(rng, mutation_rate):
            ins_idx = rng.randint(0, len(seq))  # type: ignore[attr-defined]
            new_inst = random_instruction(rng)
            seq.insert(ins_idx, new_inst)
            events.append(
                MutationEvent(
                    tick=tick,
                    source=source,
                    op_type="insert",
                    index=ins_idx,
                    old_instruction=None,
                    new_instruction=new_inst,
                )
            )

        # Deletion event (strictly respects min_length)
        if len(seq) > min_length and _prob_hit(rng, mutation_rate):
            del_idx = rng.randrange(len(seq))  # type: ignore[attr-defined]
            old_inst = seq.pop(del_idx)
            events.append(
                MutationEvent(
                    tick=tick,
                    source=source,
                    op_type="delete",
                    index=del_idx,
                    old_instruction=old_inst,
                    new_instruction=None,
                )
            )

    new_genome = make_genome(seq, min_length=min_length, max_length=max_length)
    return new_genome, events


def apply_self_mutation(
    genome: Genome,
    rng: random.Random,
    mode: int,
    pc: int,
    tick: int,
    min_length: int = DEFAULT_MIN_GENOME_LENGTH,
    max_length: int = DEFAULT_MAX_GENOME_LENGTH,
) -> tuple[Genome, MutationEvent]:
    """Execute an organism's explicit MUTATE instruction on its own genome."""
    seq = list(genome.instructions)
    if mode == 0:
        event = _mutate_substitute(seq, rng, tick, source="self_mutate")
    elif mode == 1:
        event = _mutate_operand_tweak(seq, rng, tick, source="self_mutate")
    elif mode == 2:
        next_idx = (pc + 1) % len(seq)
        event = _mutate_substitute(seq, rng, tick, source="self_mutate", index=next_idx)
    else:
        raise ValueError(f"Invalid self-mutation mode: {mode}")

    new_genome = make_genome(seq, min_length=min_length, max_length=max_length)
    return new_genome, event
