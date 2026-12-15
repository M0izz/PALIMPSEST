# PALIMPSEST — M2.1.1 C Mutation Engine & Cross-Language Conformance

> **Scope Boundary:** This document specifies and verifies **genome mutation primitive conformance** (`pal_mutate.h/.c` vs `src/palimpsest/mutation.py`) under `PAL_PRNG_PCG32_V1`. Full organism lifecycle, reproduction, VM execution, tick scheduling, and hardware timing/peripheral behaviors remain out of scope for M2.1.1.

---

## 1. Authoritative Python Semantics Audited

Derived directly from [mutation.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/mutation.py), [instruction_set.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/instruction_set.py), [genome.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/genome.py), [organism.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/organism.py), [reproduction.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/reproduction.py), and [interpreter.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/interpreter.py).

1. **Mutation rate interpretation**:
   - Python checks `0.0 <= mutation_rate <= 1.0`. Under `PAL_PRNG_PCG32_V1`, `rate` converts to an integer **Q0.32 threshold** (`[0, 2^32]`) via rounded parts-per-million (`prob_thresh_from_ppm`), stored in C as `uint64_t mutation_rate_q32`.
   - When `mutation_rate_q32 == 0`, `mutate_genome` returns an exact copy with `0` events and **0 PRNG draws**.
   - `mutation_rate == 1.0` uses `PAL_Q32_ONE = 2^32` in `uint64_t` and consumes `1` 32-bit word per Bernoulli test without `uint32_t` overflow.
2. **Per-locus substitution pass**:
   - Loops `idx = 0 .. orig_len - 1` over the **initial** genome length before indels.
   - Draws `bernoulli(rate)` for locus `idx`. Only when true does `_mutate_substitute(..., index=idx)` run (`0` index RNG draws).
3. **Substitution & retry-once rule (`_mutate_substitute`)**:
   - Samples `new_inst = random_instruction(rng)`.
   - If `new_inst == old_inst`, retries **once** via a second `random_instruction(rng)` call and commits that result even if the second draw also matches `old_inst`.
4. **Insertion pass (`allow_indel && cur_len < max_length`)**:
   - If `cur_len >= max_length`, short-circuits with **0 PRNG draws**.
   - Otherwise draws `bernoulli(rate)`; if true, draws `ins_idx = range_i32(0, cur_len)` (`below(cur_len + 1)`), draws `new_inst = random_instruction(rng)`, shifts `[ins_idx .. cur_len - 1]` right, inserts at `ins_idx`, and increments `cur_len`.
5. **Deletion pass (`allow_indel && cur_len > min_length`)**:
   - Evaluated **after insertion** using updated `cur_len` (so a `min_length == 1` genome that receives an insertion becomes eligible for deletion at `cur_len == 2`, whereas without insertion it short-circuits with **0 PRNG draws**).
   - Otherwise draws `bernoulli(rate)`; if true, draws `del_idx = below(cur_len)`, removes `del_idx`, shifts `[del_idx + 1 .. cur_len - 1]` left, and decrements `cur_len`.
6. **Self-mutation (`apply_self_mutation`)**:
   - `mode == 0` (`RANDOM_SUB`): `idx = below(cur_len)` then substitute at `idx` (with retry-once).
   - `mode == 1` (`OPERAND_TWEAK`): `idx = below(cur_len)`. If `spec->min_operand == spec->max_operand` (e.g., `NOOP`), falls back to substitute at that **same** `idx` without re-drawing `idx`. Else draws `delta_idx = below(2)` (`0 -> -1`, `1 -> +1`) and wraps modulo operand span `(old_op - min_op + delta + span) % span` (always producing a positive modulo matching Python's floor remainder).
   - `mode == 2` (`NEXT_SLOT`): `idx = (pc + 1) % cur_len` (`0` index draws), then substitute with retry-once.

---

## 2. C99 Implementation Summary (`pal_mutate.h/.c`)

- **Header**: [pal_mutate.h](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/include/palimpsest/pal_mutate.h)
- **Implementation**: [pal_mutate.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_mutate.c)
- **Transactional execution**:
  1. Validates all pointers, `pal_mutate_config_t`, input `pal_genome_t` (`[min_length, max_length]`), and `pal_mutation_event_buf_t` (`count <= capacity`, non-null `events` when `capacity > 0`) **before** modifying PRNG, output genome, or event buffers.
  2. Operates on a stack-local `pal_genome_t work` (`130 B`), a local `pal_prng_t work_rng` (`16 B`), and a bounded staging array (`pal_mutation_event_t staged[PAL_MAX_MUTATION_EVENTS]` = `66 * 16 = 1056 B` in `pal_mutate_genome`, `staged[1]` = `16 B` in `pal_mutate_self`).
  3. Validates the mutated `work` genome cleanly before copying `*rng`, `*out_genome` (safe even when `in_genome == out_genome`), committing `event_buf` / optional callback, and writing `pal_mutate_result_t`.
- **Measured RV32 Structure Sizes & Stack Frames**:
  - `sizeof(pal_mutation_event_t)` = `16 B`
  - `sizeof(pal_mutation_event_buf_t)` = `12 B`
  - `sizeof(pal_mutate_config_t)` = `24 B`
  - `sizeof(pal_mutate_result_t)` = `16 B`
  - Compiler `-fstack-usage` (`riscv-none-elf-gcc -Os`): `pal_mutate_genome` = `1392 B`, `pal_mutate_self` = `320 B`, `do_substitute` = `80 B`, `commit_events` = `48 B`, `pal_mutate_random_instruction` = `32 B` (`< 1.6 KiB` worst-case call chain against `16 KiB` RV32 stack).

---

## 3. Event Buffer & Counter Semantics

- **Emitted events vs changed instructions**: Every substitution (including an operand tweak or a retry-once substitution whose second draw still equals `old_inst`), insertion, and deletion emits one `pal_mutation_event_t` (`tick`, `index`, `sequence`, `source`, `op_type`, `has_old`, `has_new`, `old_inst`, `new_inst`).
  - `res.events_emitted` matches Python `len(events)` (`MutationEvent` records).
  - `res.events_changed_instruction` and `res.genome_changed` distinguish whether the emitted event(s) altered any instruction relative to the prior genome.
- **Fixed-capacity event buffer overflow rule**:
  - If `event_buf->count < event_buf->capacity`, each emitted event is appended in order.
  - Once `event_buf->count == event_buf->capacity`, **no earlier event is overwritten**: `event_buf->overflowed = 1` and `event_buf->dropped_count++` are updated per unstored event while mutation state, counters, callbacks, and PRNG advancement continue identically (preventing observer effect on evolution).
- **Organism counters**: `pal_mutate_apply_counters(org, events_emitted, is_inherited)` adds `events_emitted` to `org->mutation_count` (with overflow checking) and sets/increments `org->inherited_mutation_count` only when `is_inherited` is true.

---

## 4. Random-Draw Order Contract

1. `pal_mutate_random_instruction(rng)`:
   - Draw `op = pal_prng_below(rng, 10)`
   - Draw `operand = pal_prng_range_i32(rng, spec->min_operand, spec->max_operand)` (`0` draws if `min == max`, e.g., `NOOP`)
2. `do_substitute`: `[optional idx = below(len)]` -> `random_instruction` -> `[if new == old: one retry random_instruction]`
3. `do_operand_tweak`: `idx = below(len)` -> if `min == max`, fixed-`idx` `do_substitute`; else `below(2)` (`0 -> -1`, `1 -> +1`)
4. `pal_mutate_genome`: Pass 1 (`0..orig_len-1` Bernoulli + `do_substitute`) -> Pass 2 (`cur_len < max_len` Bernoulli + `range_i32(0, cur_len)` + `random_instruction`) -> Pass 3 (`cur_len > min_len` Bernoulli + `below(cur_len)`)

---

## 5. Cross-Language Verification Corpus

Executed inside `BaochipRig` ([test_mutate.elf](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/build/test_mutate.elf)) and cross-checked field-by-field in [run_mutation_conformance_emu.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/run_mutation_conformance_emu.py):

- **29 / 29** C unit tests passed (`0` failed, `0` violations, `160,989` RV32 instructions — emulator instruction count only, not Dabao silicon cycles).
- **16 / 16** valid & error fixtures matched bit-for-bit (`len`, every `opcode`/`operand`, `events_emitted`, full stored event records, retry counts, exact raw `next_u32()` words consumed, and post-mutation PRNG `(state, inc)`), including rate `0`, substitution-only, operand tweak wrap, insert-only (`seed=32`), delete-only (`seed=47`), multi-op (`seed=20`), fixed-operand `NOOP` fallback (`seed=91`), retry-to-different (`seed=181`), `min_length=1` short-circuit and ins+del growth (`seeds=3, 11`), `max_length=64` blocked insert (`seed=55`), all-miss Bernoulli (`seed=3`), retry-same `NOOP(0)` no-change event (`seed=176`), event-buffer capacity `2` overflow preserving first 2 events (`seed=20`), midstream self-mutation (`seed=1001`), and `exploratory_mutator_genome` (`seed=20261215`), plus invalid genome (`PAL_ERR_INVALID_OPCODE`), invalid config (`PAL_ERR_INVALID_ARG`), and invalid mode / aliased-input protection (`PAL_ERR_INVALID_ARG`).

---

## 6. Known Differences and Limitations

- **Organism dynamic event log vs C fixed storage**: Python appends `MutationEvent` objects to an unbounded `list[MutationEvent]` on each `Organism`; C records scalar `mutation_count` + `inherited_mutation_count` in `pal_organism_t` while streaming/capturing `pal_mutation_event_t` records through `pal_mutation_event_buf_t` / callbacks during mutation.
- **Bounded conformance scope**: Mutation primitives (`pal_mutate_genome`, `pal_mutate_self`) conform bit-for-bit; reproduction gates, VM opcode execution, metabolism, tick loop, and physical Dabao hardware behaviors remain separate subsequent milestones.
