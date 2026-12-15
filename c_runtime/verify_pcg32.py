"""Python reference implementation & test vectors for PAL_PRNG_PCG32_V1.

Matches c_runtime/src/pal_prng.c bit-for-bit across seeding, next_u32,
debiased modulo rejection `below`, signed range_i32, and Q0.32 Bernoulli trials.
"""

from __future__ import annotations

MASK32 = 0xFFFFFFFF
MASK64 = 0xFFFFFFFFFFFFFFFF
Q32_ONE = 1 << 32


def _splitmix64(x: int) -> tuple[int, int]:
    x = (x + 0x9E3779B97F4A7C15) & MASK64
    z = x
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
    z = (z ^ (z >> 31)) & MASK64
    return x, z


class Pcg32V1:
    """Bit-exact Python reference matching C99 `pal_prng_t` (PAL_PRNG_PCG32_V1)."""

    def __init__(self, seed: int) -> None:
        s = seed & MASK64
        s, init_state = _splitmix64(s)
        s, init_seq = _splitmix64(s)
        self.state = 0
        self.inc = ((init_seq << 1) | 1) & MASK64
        self.next_u32()
        self.state = (self.state + init_state) & MASK64
        self.next_u32()

    def next_u32(self) -> int:
        oldstate = self.state
        self.state = (oldstate * 6364136223846793005 + self.inc) & MASK64
        xorshifted = (((oldstate >> 18) ^ oldstate) >> 27) & MASK32
        rot = (oldstate >> 59) & 31
        return ((xorshifted >> rot) | (xorshifted << ((0 - rot) & 31))) & MASK32

    def below(self, bound: int) -> int:
        if bound <= 1:
            return 0
        threshold = (0x100000000 - bound) % bound
        while True:
            r = self.next_u32()
            if r >= threshold:
                return r % bound

    def range_i32(self, lo: int, hi: int) -> int:
        if hi < lo:
            raise ValueError("hi must be >= lo")
        span = (hi - lo) + 1
        return lo + self.below(span)

    @staticmethod
    def prob_thresh_from_ppm(ppm: int) -> int:
        if not (0 <= ppm <= 1_000_000):
            raise ValueError("ppm must be in [0, 1000000]")
        return (ppm * Q32_ONE + 500_000) // 1_000_000

    def bernoulli_q32(self, thresh_q32: int) -> bool:
        if thresh_q32 == 0:
            return False
        return self.next_u32() < thresh_q32


def generate_reference_vectors() -> dict[str, object]:
    r42 = Pcg32V1(42)
    v42 = [r42.next_u32() for _ in range(8)]

    r_base = Pcg32V1(20261215)
    v_base = [r_base.next_u32() for _ in range(8)]

    r_b = Pcg32V1(1001)
    below10 = [r_b.below(10) for _ in range(8)]
    range_m4_4 = [r_b.range_i32(-4, 4) for _ in range(8)]
    t_0 = Pcg32V1.prob_thresh_from_ppm(0)
    t_60k = Pcg32V1.prob_thresh_from_ppm(60_000)
    t_1m = Pcg32V1.prob_thresh_from_ppm(1_000_000)
    bern_60k = sum(1 for _ in range(1000) if r_b.bernoulli_q32(t_60k))
    return {
        "seed42_u32": v42,
        "seed20261215_u32": v_base,
        "seed1001_below10": below10,
        "seed1001_range_m4_4": range_m4_4,
        "thresh_0": t_0,
        "thresh_60000ppm": t_60k,
        "thresh_1000000ppm": t_1m,
        "seed1001_bern60k_hits_in_1000": bern_60k,
    }


if __name__ == "__main__":
    vecs = generate_reference_vectors()
    print("PAL_PRNG_PCG32_V1 Python Reference Vectors:")
    print("  seed=42 u32[0..7]:       ", [f"0x{x:08X}" for x in vecs["seed42_u32"]])
    print("  seed=20261215 u32[0..7]: ", [f"0x{x:08X}" for x in vecs["seed20261215_u32"]])
    print("  seed=1001 below(10):     ", vecs["seed1001_below10"])
    print("  seed=1001 range(-4,4):   ", vecs["seed1001_range_m4_4"])
    print(f"  thresh(60000 ppm):        0x{vecs['thresh_60000ppm']:08X} ({vecs['thresh_60000ppm']})")
    print(f"  seed=1001 bern(60k) /1k:  {vecs['seed1001_bern60k_hits_in_1000']}")
