"""Deterministic PRNG backends for PALIMPSEST (historical MT19937 and cross-language PCG32 V1)."""

from __future__ import annotations

import random
from typing import Protocol, Sequence, TypeVar

PRNG_MT19937 = "MT19937"
PRNG_PCG32_V1 = "PAL_PRNG_PCG32_V1"
SUPPORTED_PRNG_BACKENDS: tuple[str, ...] = (PRNG_MT19937, PRNG_PCG32_V1)

_MASK32 = 0xFFFFFFFF
_MASK64 = 0xFFFFFFFFFFFFFFFF
_Q32_ONE = 1 << 32
_T = TypeVar("_T")


class RngLike(Protocol):
    """Protocol satisfied by both random.Random (MT19937) and Pcg32Random."""

    def randint(self, a: int, b: int) -> int: ...
    def randrange(self, stop: int) -> int: ...
    def choice(self, seq: Sequence[_T]) -> _T: ...
    def shuffle(self, x: list[_T]) -> None: ...


def validate_prng_backend(backend: str) -> None:
    """Validate explicit PRNG backend identifier without silent fallback."""
    if backend not in SUPPORTED_PRNG_BACKENDS:
        raise ValueError(
            f"Unsupported prng_backend {backend!r}; expected one of {SUPPORTED_PRNG_BACKENDS}"
        )


def _splitmix64(x: int) -> tuple[int, int]:
    """Advance SplitMix64 state and return (updated_x, output_u64)."""
    x = (x + 0x9E3779B97F4A7C15) & _MASK64
    z = x
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & _MASK64
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & _MASK64
    z = (z ^ (z >> 31)) & _MASK64
    return x, z


class Pcg32Random:
    """Pure-Python PAL_PRNG_PCG32_V1 implementation bit-exact with c_runtime/src/pal_prng.c.

    Does not inherit from or delegate to Python's stdlib `random.Random`.
    """

    backend_id: str = PRNG_PCG32_V1

    def __init__(self, seed: int = 0) -> None:
        self.state: int = 0
        self.inc: int = 1
        self.seed(seed)

    def seed(self, seed: int) -> None:
        """Initialize `(state, inc)` using two SplitMix64 steps and canonical O'Neill warm-up."""
        if isinstance(seed, bool) or not isinstance(seed, int):
            raise TypeError(f"seed must be an integer, got {type(seed).__name__}")
        s = seed & _MASK64
        s, init_state = _splitmix64(s)
        s, init_seq = _splitmix64(s)

        self.state = 0
        self.inc = ((init_seq << 1) | 1) & _MASK64
        self.next_u32()
        self.state = (self.state + init_state) & _MASK64
        self.next_u32()

    def next_u32(self) -> int:
        """Advance PCG32 state and return an unsigned 32-bit XSH-RR output."""
        oldstate = self.state
        self.state = (oldstate * 6364136223846793005 + self.inc) & _MASK64
        xorshifted = (((oldstate >> 18) ^ oldstate) >> 27) & _MASK32
        rot = (oldstate >> 59) & 31
        return ((xorshifted >> rot) | (xorshifted << ((0 - rot) & 31))) & _MASK32

    def below(self, bound: int) -> int:
        """Return unbiased integer in `[0, bound)` matching C `pal_prng_below`.

        - `bound <= 0`: raises ValueError without modifying state.
        - `bound == 1`: returns 0 without advancing state.
        """
        if isinstance(bound, bool) or not isinstance(bound, int):
            raise TypeError(f"bound must be an integer, got {type(bound).__name__}")
        if bound <= 0:
            raise ValueError(f"bound must be >= 1, got {bound}")
        if bound > _MASK32:
            raise OverflowError(f"bound {bound} exceeds uint32_t max")
        if bound == 1:
            return 0

        threshold = (_Q32_ONE - bound) % bound
        while True:
            r = self.next_u32()
            if r >= threshold:
                return r % bound

    def range_i32(self, lo: int, hi: int) -> int:
        """Return unbiased inclusive integer in `[lo, hi]` matching C `pal_prng_range_i32`."""
        if any(isinstance(v, bool) or not isinstance(v, int) for v in (lo, hi)):
            raise TypeError("lo and hi must be integers")
        if hi < lo:
            raise ValueError(f"Empty range [{lo}, {hi}]")
        span = (hi - lo) + 1
        if span > _MASK32:
            raise OverflowError(f"Range span {span} exceeds uint32_t max")
        return lo + self.below(span)

    @staticmethod
    def prob_thresh_from_ppm(ppm: int) -> int:
        """Convert integer parts-per-million `[0, 1_000_000]` to Q0.32 threshold `[0, 2^32]`."""
        if isinstance(ppm, bool) or not isinstance(ppm, int):
            raise TypeError(f"ppm must be an integer, got {type(ppm).__name__}")
        if not (0 <= ppm <= 1_000_000):
            raise ValueError(f"ppm must be in [0, 1000000], got {ppm}")
        return (ppm * _Q32_ONE + 500_000) // 1_000_000

    @classmethod
    def prob_thresh_from_rate(cls, rate: float) -> int:
        """Convert probability `[0.0, 1.0]` to Q0.32 threshold `[0, 2^32]` via rounded ppm."""
        if isinstance(rate, bool) or not isinstance(rate, (int, float)):
            raise TypeError(f"rate must be numeric, got {type(rate).__name__}")
        if not (0.0 <= rate <= 1.0):
            raise ValueError(f"rate must be in [0.0, 1.0], got {rate}")
        if rate == 0.0:
            return 0
        if rate == 1.0:
            return _Q32_ONE
        ppm = int(round(rate * 1_000_000.0))
        return cls.prob_thresh_from_ppm(ppm)

    def bernoulli_q32(self, thresh_q32: int) -> bool:
        """Perform Bernoulli trial using Q0.32 integer threshold `[0, 2^32]`.

        - `thresh_q32 == 0`: returns False without advancing state.
        - `thresh_q32 == 2^32`: draws one u32 (advances state identically to C) and returns True.
        - Invalid threshold outside `[0, 2^32]`: raises ValueError without modifying state.
        """
        if isinstance(thresh_q32, bool) or not isinstance(thresh_q32, int):
            raise TypeError(f"thresh_q32 must be an integer, got {type(thresh_q32).__name__}")
        if not (0 <= thresh_q32 <= _Q32_ONE):
            raise ValueError(f"thresh_q32 must be in [0, 2^32], got {thresh_q32}")
        if thresh_q32 == 0:
            return False
        return self.next_u32() < thresh_q32

    def bernoulli(self, rate: float) -> bool:
        """Convenience wrapper converting `rate` in `[0.0, 1.0]` to Q0.32 threshold first."""
        thresh = self.prob_thresh_from_rate(rate)
        return self.bernoulli_q32(thresh)

    # Random.Random-compatible engine interface helpers
    def randrange(self, stop: int) -> int:
        return self.below(stop)

    def randint(self, a: int, b: int) -> int:
        return self.range_i32(a, b)

    def choice(self, seq: Sequence[_T]) -> _T:
        if len(seq) == 0:
            raise IndexError("Cannot choose from an empty sequence")
        return seq[self.below(len(seq))]

    def shuffle(self, x: list[_T]) -> None:
        """In-place reverse Fisher-Yates shuffle matching Python's `random.shuffle` order."""
        for i in range(len(x) - 1, 0, -1):
            j = self.below(i + 1)
            x[i], x[j] = x[j], x[i]


def create_rng(seed: int, backend: str = PRNG_MT19937) -> random.Random | Pcg32Random:
    """Instantiate the explicitly configured deterministic PRNG backend."""
    validate_prng_backend(backend)
    if backend == PRNG_MT19937:
        return random.Random(seed)
    return Pcg32Random(seed)
