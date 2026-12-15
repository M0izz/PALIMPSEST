"""Cross-language PRNG conformance and Python backend integration tests (M2.0.2)."""

from __future__ import annotations

import pytest

from palimpsest import (
    PRNG_MT19937,
    PRNG_PCG32_V1,
    Instruction,
    Opcode,
    Pcg32Random,
    ReproductionConfig,
    Simulation,
    SimulationConfig,
    create_rng,
    default_forager_genome,
    make_genome,
    mutate_genome,
)
from palimpsest.instruction_set import random_instruction


def test_pcg32_regression_anchor_vectors() -> None:
    r42 = Pcg32Random(42)
    assert [r42.next_u32() for _ in range(8)] == [
        0xD11DD51F,
        0xA9B04C45,
        0xB5D97AA9,
        0xA9EAB6CE,
        0xF63FD201,
        0x9D8FEFEB,
        0xD91E3411,
        0xF1BCFFCC,
    ]

    r_base = Pcg32Random(20261215)
    assert [r_base.next_u32() for _ in range(8)] == [
        0x234301EA,
        0xD72EDC91,
        0x4F21FEC5,
        0x8608BF3C,
        0x2C7BB62E,
        0x379B0938,
        0x30B2C0CC,
        0xCD6699B5,
    ]

    r1001 = Pcg32Random(1001)
    assert [r1001.below(10) for _ in range(8)] == [9, 4, 5, 6, 2, 9, 2, 5]


def test_pcg32_seed_determinism_distinctness_and_wrap() -> None:
    a1 = Pcg32Random(20261215)
    a2 = Pcg32Random(20261215)
    b = Pcg32Random(20261216)

    s1 = [a1.next_u32() for _ in range(32)]
    s2 = [a2.next_u32() for _ in range(32)]
    s3 = [b.next_u32() for _ in range(32)]
    assert s1 == s2
    assert s1 != s3

    # Signed/large seeds map consistently mod 2^64
    neg1 = Pcg32Random(-1)
    u64max = Pcg32Random(0xFFFFFFFFFFFFFFFF)
    assert [neg1.next_u32() for _ in range(16)] == [u64max.next_u32() for _ in range(16)]


def test_pcg32_rejection_sampling_and_edge_cases_preserve_state() -> None:
    # Rejection sampling at bound = 3_000_000_000 (~30.15% rejection rate)
    bound = 3_000_000_000
    thresh = ((1 << 32) - bound) % bound
    rng = Pcg32Random(123456)
    shadow = Pcg32Random(123456)
    for _ in range(32):
        val = rng.below(bound)
        while True:
            r = shadow.next_u32()
            if r >= thresh:
                expected = r % bound
                break
        assert val == expected
        assert (rng.state, rng.inc) == (shadow.state, shadow.inc)

    # Zero-draw edge cases & invalid inputs never alter PRNG state
    saved = (rng.state, rng.inc)
    assert rng.below(1) == 0
    assert (rng.state, rng.inc) == saved
    assert rng.range_i32(7, 7) == 7
    assert (rng.state, rng.inc) == saved
    assert rng.bernoulli_q32(0) is False
    assert rng.bernoulli(0.0) is False
    assert (rng.state, rng.inc) == saved

    for fn in (
        lambda: rng.below(0),
        lambda: rng.below(-5),
        lambda: rng.range_i32(10, 5),
        lambda: rng.bernoulli_q32(-1),
        lambda: rng.bernoulli_q32((1 << 32) + 1),
        lambda: rng.choice([]),
    ):
        with pytest.raises((ValueError, IndexError)):
            fn()
        assert (rng.state, rng.inc) == saved

    # Probability == 1.0 uses 2^32 in Q0.32 and consumes 1 draw without uint32 overflow
    t_one = Pcg32Random.prob_thresh_from_ppm(1_000_000)
    assert t_one == (1 << 32)
    r_one = Pcg32Random(77)
    r_raw = Pcg32Random(77)
    for _ in range(32):
        assert r_one.bernoulli_q32(t_one) is True
        r_raw.next_u32()
    assert (r_one.state, r_one.inc) == (r_raw.state, r_raw.inc)


def test_pcg32_shuffle_and_mutation_draw_order() -> None:
    rng = Pcg32Random(99)
    rng_ref = Pcg32Random(99)
    items = list(range(16))
    items_ref = list(range(16))
    rng.shuffle(items)
    for i in range(len(items_ref) - 1, 0, -1):
        j = rng_ref.below(i + 1)
        items_ref[i], items_ref[j] = items_ref[j], items_ref[i]
    assert items == items_ref
    assert rng.state == rng_ref.state

    # Mutation rate 0.0 performs zero draws
    g = default_forager_genome()
    r_m = Pcg32Random(55)
    before = (r_m.state, r_m.inc)
    g2, ev = mutate_genome(g, r_m, mutation_rate=0.0)
    assert g2 == g and ev == []
    assert (r_m.state, r_m.inc) == before

    # Verify exact random_instruction draw sequence: op choice -> operand range
    r_ins = Pcg32Random(88)
    r_manual = Pcg32Random(88)
    inst = random_instruction(r_ins)
    op = Opcode(r_manual.below(10))
    from palimpsest import INSTRUCTION_SPECS

    spec = INSTRUCTION_SPECS[op]
    opnd = r_manual.range_i32(spec.min_operand, spec.max_operand)
    assert inst == Instruction(op, opnd)
    assert (r_ins.state, r_ins.inc) == (r_manual.state, r_manual.inc)


def test_simulation_backend_selection_and_validation() -> None:
    cfg_default = SimulationConfig()
    assert cfg_default.prng_backend == PRNG_MT19937

    with pytest.raises(ValueError, match="Unsupported prng_backend"):
        SimulationConfig(prng_backend="UNKNOWN_RNG")

    with pytest.raises(ValueError, match="Unsupported prng_backend"):
        create_rng(42, "NONEXISTENT")

    s_pcg1 = Simulation(
        SimulationConfig(seed=20261215, ticks=40, prng_backend=PRNG_PCG32_V1, reproduction=ReproductionConfig(mutation_rate=0.06))
    ).run()
    s_pcg2 = Simulation(
        SimulationConfig(seed=20261215, ticks=40, prng_backend=PRNG_PCG32_V1, reproduction=ReproductionConfig(mutation_rate=0.06))
    ).run()
    assert s_pcg1.prng_backend == PRNG_PCG32_V1
    assert s_pcg1.final_population == s_pcg2.final_population
    assert s_pcg1.total_births == s_pcg2.total_births
    assert s_pcg1.total_mutations == s_pcg2.total_mutations
    assert s_pcg1.cumulative_virtual_execution_cost == s_pcg2.cumulative_virtual_execution_cost
