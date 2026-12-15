# PALIMPSEST — M2.0.2 Cross-Language PRNG Conformance (`PAL_PRNG_PCG32_V1`)

## 1. Backend Versioning Policy

- **Historical Default (`"MT19937"`)**: Python `random.Random(seed)`. Preserves all M1.1, M1.1.2, M1.2, and M1.2.2 benchmarks bit-for-bit (`seed=20261215`: `final_pop=64, births=200, deaths=152, mutations=277, vcost=103033`).
- **Cross-Language Shared Contract (`"PAL_PRNG_PCG32_V1"`)**: Implemented identically in C99 ([pal_prng.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_prng.c)) and pure Python ([prng.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/prng.py)) without calling stdlib `random`. Explicitly selectable via `SimulationConfig(prng_backend="PAL_PRNG_PCG32_V1")`; unsupported backend strings raise `ValueError` with zero silent fallback.
- **No Global RNG**: All draws go through `Simulation.rng` (never module-level `random.*`).

---

## 2. Seed Initialization Contract (`pal_prng_seed` / `Pcg32Random.seed`)

- **Input**: `seed` masked strictly to 64 unsigned bits (`uint64_t` in C; `seed & 0xFFFFFFFFFFFFFFFF` in Python). Negative integers or wider Python integers map identically via two's-complement 64-bit wrap. Booleans are rejected in Python (`TypeError`).
- **SplitMix64 State Expansion**:
  1. `s = seed & MASK64`
  2. `init_state = splitmix64(&s)`
  3. `init_seq = splitmix64(&s)`
  Where `splitmix64(&s)` updates `s = (s + 0x9E3779B97F4A7C15ULL)` mod $2^{64}$, then mixes `z = s`:
  - `z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL`
  - `z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL`
  - `z = z ^ (z >> 31)` (all modulo $2^{64}$).
- **PCG32 Initialization**:
  1. `rng->state = 0ULL`, `rng->inc = (init_seq << 1) | 1ULL` (guaranteeing odd increment for maximal $2^{64}$ period).
  2. Call `next_u32()` once (advances `state` to `inc`).
  3. `rng->state = (rng->state + init_state) & MASK64`.
  4. Call `next_u32()` once (discarded warm-up output).

---

## 3. Shared Primitive Operations

### 3.1 `next_u32`

- **C API**: `uint32_t pal_prng_next_u32(pal_prng_t *rng)`
- **Python API**: `Pcg32Random.next_u32(self) -> int`
- **Inputs / Preconditions**: Non-null initialized RNG state. (`NULL` in C returns `0U` safely without UB).
- **Output Type & Range**: Unsigned 32-bit integer in `[0, 0xFFFFFFFF]`.
- **Words Consumed**: Exactly `1` state transition (`oldstate * 6364136223846793005ULL + inc` mod $2^{64}$).
- **Output Permutation (PCG-XSH-RR 64/32)**:
  - `xorshifted = uint32(((oldstate >> 18) ^ oldstate) >> 27)`
  - `rot = uint32(oldstate >> 59)`
  - `out = (xorshifted >> rot) | (xorshifted << ((0 - rot) & 31))` (masked to 32 bits).

### 3.2 `below(bound)`

- **C API**: `uint32_t pal_prng_below(pal_prng_t *rng, uint32_t bound)` / `pal_status_t pal_prng_below_checked(pal_prng_t *rng, uint32_t bound, uint32_t *out)`
- **Python API**: `Pcg32Random.below(self, bound: int) -> int` (and `randrange(stop)`)
- **Valid Input**: `bound` integer in `[1, 0xFFFFFFFF]`.
- **Invalid Input Behavior**: If `bound == 0` (or `<= 0` in Python / `> UINT32_MAX`), returns `PAL_ERR_INVALID_ARG` (`0U` unchecked) in C or raises `ValueError` / `OverflowError` in Python **without advancing `rng->state`**.
- **Output Range**: `[0, bound - 1]`.
- **Zero-Draw Edge Case**: If `bound == 1`, returns `0` immediately with **`0` PRNG state transitions**.
- **Rejection Sampling (`bound >= 2`)**:
  - `threshold = (2^32 - bound) % bound` (`(uint32_t)(0U - bound) % bound` in C).
  - Draw `r = next_u32()`. Reject and loop ONLY if `r < threshold`. Accept and return `r % bound` when `r >= threshold`.
  - Consumes `1 + k_reject` 32-bit words (`1` on first acceptance).

### 3.3 `range_i32(low, high)`

- **C API**: `pal_status_t pal_prng_range_i32(pal_prng_t *rng, int32_t lo, int32_t hi, int32_t *out)`
- **Python API**: `Pcg32Random.range_i32(self, lo: int, hi: int) -> int` (and `randint(a, b)`)
- **Valid Input**: Signed `int32_t` bounds `lo <= hi` whose inclusive span `(int64_t)hi - (int64_t)lo + 1 <= UINT32_MAX`.
- **Invalid Input Behavior**: If `hi < lo` -> `PAL_ERR_INVALID_ARG` (`ValueError` in Python); if span `> UINT32_MAX` -> `PAL_ERR_OVERFLOW`; state **preserved unchanged**.
- **Execution**: `span = (uint32_t)((int64_t)hi - (int64_t)lo + 1)`; returns `lo + (int32_t)below(span)`. Consumes `0` words if `lo == hi`, else `1 + k_reject` words.

### 3.4 `prob_thresh_from_ppm` & `bernoulli_q32`

- **Avoids IEEE-754 Float Comparisons**: Shared contract uses exact integer `uint64_t` **Q0.32 thresholds in `[0, 2^32]`** (`PAL_Q32_ONE = 0x100000000ULL`), explicitly storing `2^32` in `uint64_t` so `p = 1.0` never overflows `uint32_t`.
- **PPM Conversion**: For integer `ppm` in `[0, 1_000_000]`:
  `thresh_q32 = (ppm * 2^32 + 500_000) // 1_000_000`.
  (Python rates `[0.0, 1.0]` convert cleanly: `0.0 -> 0`, `1.0 -> 2^32`, otherwise `ppm = round(rate * 1_000_000)` -> `prob_thresh_from_ppm(ppm)`).
- **C API**: `bool pal_prng_bernoulli_q32(pal_prng_t *rng, uint64_t thresh_q32)` / `pal_status_t pal_prng_bernoulli_q32_checked(pal_prng_t *rng, uint64_t thresh_q32, bool *out)`
- **Python API**: `Pcg32Random.bernoulli_q32(self, thresh_q32: int) -> bool`
- **Edge Cases**:
  - `thresh_q32 > 2^32`: Invalid input -> `PAL_ERR_INVALID_ARG` / `ValueError`, **zero state change**.
  - `thresh_q32 == 0` (`p = 0%`): Always returns `false`, consumes **`0` words** (preserves RNG state).
  - `thresh_q32 == 2^32` (`p = 100%`): Draws `1` `uint32_t` word `r` (`(uint64_t)r < 0x100000000ULL` is always `true`), keeping draw count aligned with intermediate probabilities (`0 < p <= 1`).
  - `0 < thresh_q32 < 2^32`: Draws `1` word `r`, returns `(uint64_t)r < thresh_q32`.

---

## 4. Simulation & Mutation Random-Draw Order Contract

Every stochastic operation in Python ([simulation.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/simulation.py), [environment.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/environment.py), [instruction_set.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/instruction_set.py), [mutation.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/mutation.py)) follows this mandatory exact draw sequence:

1. **Grid Resource Jitter (`Environment.__init__`)**:
   - Only if `initial_resource_jitter > 0`, loop `y = 0..height-1`, inner `x = 0..width-1`, drawing `range_i32(-jitter, +jitter)` per cell.
2. **Founder Cell Placement (`Simulation._spawn_founders`)**:
   - For founder `idx = 0..initial_population-1`, enumerate open cells `(x, y)` in row-major order (`y` outer, `x` inner), draw `below(len(open_coords))`.
3. **Tick Turn-Order Shuffle (`Simulation.step`)**:
   - Starting from `turn_order = list(living)`, iterate `i = n - 1` down to `1`: draw `j = below(i + 1)` and swap `turn_order[i], turn_order[j]`.
4. **`random_instruction` Primitive (`instruction_set.py`)**:
   1. Draw `op_idx = below(len(allowed_opcodes))` (`below(10)` for `ALL_OPCODES`).
   2. Using `spec = INSTRUCTION_SPECS[allowed_opcodes[op_idx]]`, draw `operand = range_i32(spec.min_operand, spec.max_operand)`.
5. **`_mutate_substitute` (`mutation.py`)**:
   1. If target `index` is unspecified: draw `idx = below(len(seq))`. (If `index` is provided, e.g. locus pass or `MUTATE(2)`, `0` index draws).
   2. Draw `new_inst = random_instruction(rng)`.
   3. Retry-once rule: if `new_inst == old_inst`, draw `new_inst = random_instruction(rng)` **once** more.
6. **`_mutate_operand_tweak` (`MUTATE(1)`)**:
   1. Draw `idx = below(len(seq))`.
   2. If `spec.min_operand == spec.max_operand` (fixed-operand opcode such as `NOOP`), call `_mutate_substitute(..., index=idx)` (no second `idx` draw).
   3. Else draw `delta_idx = below(2)` (`0 -> -1`, `1 -> +1`) and wrap modulo operand span.
7. **`mutate_genome` (`REPRODUCE` inheritance)**:
   - If `mutation_rate == 0.0`: return copy immediately (`0` draws).
   - **Pass 1 — Per-locus Substitution**: For `idx = 0..len(seq)-1`, draw `bernoulli(mutation_rate)`; if `true`, invoke `_mutate_substitute(index=idx)`.
   - **Pass 2 — Insertion (`allow_indel && len(seq) < max_length`)**: Draw `bernoulli(mutation_rate)`; if `true`, draw `ins_idx = range_i32(0, len(seq))` (`below(len(seq) + 1)`), then `new_inst = random_instruction(rng)`, then insert.
   - **Pass 3 — Deletion (`allow_indel && len(seq) > min_length`)**: Draw `bernoulli(mutation_rate)` (note: even if `allow_indel`, checked after Pass 2); if `true`, draw `del_idx = below(len(seq))` using **updated post-insertion length**, then remove slot.
8. **`apply_self_mutation` (`MUTATE(mode)`)**:
   - `mode == 0`: `_mutate_substitute` (random slot).
   - `mode == 1`: `_mutate_operand_tweak`.
   - `mode == 2`: `_mutate_substitute(index=(pc + 1) % len(seq))`.

*(Note: C runtime reproduction, mutation, and VM execution conformance against this draw specification remain to be implemented in M2.1+; in M2.0.2, Python and C primitives agree on Sections 2–3, while Python routes full simulations through `Pcg32Random`.)*
