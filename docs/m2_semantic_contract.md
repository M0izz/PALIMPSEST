# PALIMPSEST — M2.0.0 C99 Semantic Contract & PRNG Specification

## 1. Exact Simulation Lifecycle & Tick Order

Derived directly from [simulation.py](../src/palimpsest/simulation.py), [environment.py](../src/palimpsest/environment.py), [interpreter.py](../src/palimpsest/interpreter.py), and [reproduction.py](../src/palimpsest/reproduction.py).

### 1.1 Initialization (`pal_sim_init`)

1. Seed `sim->rng` from `config.seed` (`uint64_t`).
2. Populate grid row-major (`for y in 0..height-1`, `for x in 0..width-1`): if `jitter > 0`, draw `j = rng_range_incl(-jitter, +jitter)` else `0`; set `cell.resources = clamp(initial_cell_resources + j, 0, max_cell_resources)`.
3. Spawn `idx = 0..initial_population-1`:
   - Collect all `(x, y)` in row-major (`y` outer, `x` inner) where `occupant_count < cell_capacity`. If none -> `PAL_ERR_ENV_CAPACITY`.
   - Select `genome = founder_templates[idx % template_count]`.
   - If `memory_budget.has_budget_limit`: check `can_allocate_child(living_lens, lineage_count, genome.length)`. If false -> increment `allocation_failures`, return `PAL_ERR_MEMORY_BUDGET`.
   - Allocate contiguous `organism_id` (`1, 2, ...`), `parent_id = 0`, `generation = 0`, `birth_tick = 0`, `age = 0`, `energy = initial_energy`, `pc = 0`, `r_sense = 0`. Record initial memory snapshot peak.

### 1.2 Per-Tick Execution (`pal_sim_step`)

1. Record `consumed_before = env.total_resources_consumed`; initialize `tick_peak_mem` from current snapshot.
2. **Environment Replenish**: If `replenish_rate > 0`, row-major over cells (`y` outer, `x` inner): add `min(replenish_rate, max_cell_resources - cell.resources)`; accumulate `total_resources_replenished`.
3. **Deterministic Turn Shuffle**: Copy `living_slots[0..living_count-1]` into `turn_order[]`; apply Fisher-Yates shuffle from `sim->rng`.
4. **Sequential Organism Turns**: `new_children_count = 0`; for each slot in `turn_order[]`:
   - If `!org.alive`: continue.
   - Execute `pal_interp_execute_tick(org, ...)`:
     - If child spawned: append to `new_children[]`, `lineage`, `tick_births++`. *(Transient memory peak was ALREADY updated inside `attempt_reproduction` immediately upon allocation).*
   - If `!org.alive`: call `env.remove_occupant(org.organism_id, org.x, org.y)` (preserving cell occupant slice order by shifting left), `lineage.record_death`, increment `deaths_lifespan` (if `lifespan_reached`) or `deaths_energy` (otherwise).
5. **Rebuild Living Array**: Compact dead slots out of `living_slots[]` preserving surviving order, append `new_children[]` (`generation = parent.generation + 1`, `execution_count = 0`). **Newborns NEVER execute in their birth tick.**
6. **End-of-Tick Accounting**: Update `cumulative_virtual_cost`, instruction counters, `end_snap = snapshot_memory()`, update peak (`max(tick_peak_mem, end_snap.used)`), compute `TickMetrics`, increment `current_tick`.

---

## 2. Per-Organism Interpreter Transitions

1. If `!org.alive`: return empty result. Reset `org.reproduced_this_tick = 0`.
2. **Genome Validation**: Verify `min_genome_length <= genome.length <= max_genome_length` and all instructions valid.
3. **Basal Metabolic Upkeep**: If `basal_metabolic_cost > 0`:
   - If `org.energy <= basal_metabolic_cost`: `org.energy = 0`, `org.kill(tick, ENERGY_EXHAUSTED)`, skip loop (**does NOT increment `instructions_attempted`**). Jump to Step 5.
   - Else `org.energy -= basal_metabolic_cost`.
4. **Bounded Instruction Loop**: If `!org.permanently_halted`, `budget = max_instructions_per_tick`; while `budget > 0 && org.alive && !org.permanently_halted`:
   - Wrap `if (org.pc >= genome.length) org.pc %= genome.length;`.
   - Fetch `inst = genome.code[org.pc]`, increment `result.instructions_attempted`.
   - Compute `vcost = exec_profile.op_virtual_costs[inst.opcode]`.
   - **Virtual Budget Throttle Check**: If `exec_profile.has_virtual_budget && (result.virtual_cost + vcost > exec_profile.virtual_budget_per_tick)`:
     - `result.throttled_by_budget = 1`, `result.instructions_blocked_by_budget++`, `result.throttled_instruction_counts[inst.opcode]++`, **`break`** (**no PC advance, no energy deduction**).
   - **Decode Energy Check**: If `org.energy < spec.energy_cost`:
     - `result.instructions_rejected_by_energy++`, `result.energy_rejected_instruction_counts[inst.opcode]++`, `org.energy = 0`, `org.kill(tick, ENERGY_EXHAUSTED)`, **`break`**.
   - **Commit Decode**: `org.energy -= spec.energy_cost`, `org.execution_count++`, `org.virtual_cost_total += vcost`, `result.instructions_executed++`, `result.virtual_cost += vcost`, `result.instruction_counts[inst.opcode]++`, `budget--`.
   - Execute opcode (`advance = 1`, `yield_tick = 0`).
   - If `advance > 0 && genome.length > 0`: `org.pc = (org.pc + advance) % genome.length`.
   - Post-instruction energy check: `if (org.energy <= 0) { org.energy = 0; org.kill(tick, ENERGY_EXHAUSTED); break; }`.
   - If `yield_tick`: `break`.
5. **Post-Loop Aging**: If `org.alive`: `org.age++`; if `org.age >= org.max_lifespan`: `org.kill(tick, LIFESPAN_REACHED)`.

---

## 3. Complete Opcode Semantic Table

All `spec.energy_cost` and reference `virtual_cost` values match [instruction_set.py](../src/palimpsest/instruction_set.py). Asymmetric (`ASYMMETRIC_EXPERIMENTAL`) and uniform (`UNIFORM_CAPPED`) virtual costs override only `vcost` via `exec_profile`.

| Opcode | Code | Operands | E-Cost | V-Cost (`Ref / Asym / Unif`) | Exact State & Environment Transition | PC & Yield | Failure / Edge Behavior |
| --- | ---: | --- | ---: | --- | --- | --- | --- |
| `NOOP` | `0` | `0` | `1` | `1 / 1 / 4` | No state modification | `(pc+1)%L` | N/A |
| `SENSE` | `1` | `0..3` | `1` | `2 / 4 / 4` | `r_sense =`: `0`: local `cell.resources`; `1`: local `cell.occupant_count`; `2`: `best_neighbor_dir(N=0,E=1,S=2,W=3; strict '>' over current res, else 4)`; `3`: `org.energy` | `(pc+1)%L` | Invalid op rejected at validation |
| `MOVE` | `2` | `0..4` | `2` | `3 / 7 / 4` | `dir = (r_sense < 4 ? r_sense : -1)` if `op==4` else `op`. If `0 <= dir < 4`, target in bounds & `!= (x,y)` & `target.occupants < cell_cap`: move occupant to target tail, update `x,y` | `(pc+1)%L` | Out-of-bounds/full/stay: no-op movement; still pays energy/vcost |
| `GATHER` | `3` | `0..16` | `1` | `2 / 3 / 4` | `want = (op==0) ? env.max_gather_per_op : op`; `room = max(0, env.max_cargo_resources - stored_resources)`; `taken = env.harvest(x,y, min(want, room))`; `stored_resources += taken` | `(pc+1)%L` | Empty cell / full cargo: `taken=0`, still pays costs |
| `METABOLIZE` | `4` | `0..16` | `1` | `2 / 3 / 4` | `want = (op==0) ? stored_resources : op`; `units = min(want, stored_resources)`; if `units>0`: `stored_resources -= units`; `energy = min(max_energy, energy + units * energy_per_resource)` | `(pc+1)%L` | `0` cargo: no energy gain; clamped at `max_energy` |
| `REPRODUCE` | `5` | `0..1` | `1` (+repro cost) | `5 / 10 / 4` | Gates in strict order: `alive` -> `!reproduced_this_tick` -> `energy >= threshold` -> `age >= min_age` -> `cur_pop < max_pop` -> `find_repro_cell(0=same first; 1=adj first)` -> `mutate_genome` -> `memory_check(child_len)` -> alloc slot/ID + `add_occupant` -> `on_memory_allocated(child_len)` -> `energy -= repro_cost`; `repro_count++`; `reproduced_this_tick=1`; spawn child (`age=0`, `pc=0`, `gen=p.gen+1`, `energy=min(max_e, off_e)`) | `(pc+1)%L` | Any gate failure: increments `repro_failures` & specific reason counter; does NOT burn ID, deduct `repro_cost`, or inflate peak mem |
| `MUTATE` | `6` | `0..2` | `2` | `4 / 8 / 4` | Self-mutation (`apply_self_mutation`, fixed length): `0`=random slot substitute; `1`=random slot operand `+-1 mod span` (falls back to substitute at SAME `idx` if `min==max`); `2`=substitute `(pc+1)%L`. Note: substitute retries ONCE if `new == old`. Guarded by `genome_growth_check` if length ever grew | `(pc+1)%L` | If growth rejected, `on_memory_failure` called and genome left unchanged |
| `SKIP_IF` | `7` | `0..3` | `1` | `1 / 2 / 4` | `cond =` (`0`: `r_sense==0`; `1`: `r_sense>0`; `2`: `stored_resources==0`; `3`: `energy >= repro_threshold`) | `cond ? (pc+2)%L : (pc+1)%L` | `L==1` wraps cleanly to `0` |
| `WAIT` | `8` | `0..4` | `0` | `1 / 1 / 4` | Yield remainder of this tick | `(pc+1)%L`, `yield=1` | Terminates tick loop; `throttled_by_budget` stays `0` |
| `HALT` | `9` | `0..1` | `0` | `1 / 1 / 4` | `0`: stop tick and reset `pc=0`; `1`: set `permanently_halted=1` | `pc=0` (if `op==0`); `advance=0`, `yield=1` | `HALT(1)` prevents future loops forever, still pays basal upkeep & ages |

### 3.1 `mutate_genome` Execution Order (`REPRODUCE` inheritance)

When `mutation_rate > 0`:
1. Make mutable copy `seq[0..len-1]`.
2. **Per-locus substitutions** (`for idx in 0..len-1`): draw Bernoulli `rate`; if hit, draw `sub_inst = random_instruction(rng)`; if `sub_inst == seq[idx]`, draw ONCE more `random_instruction(rng)`; replace `seq[idx]`.
3. **Insertion** (if `allow_indel && len < max_length`): draw Bernoulli `rate`; if hit, draw `ins_idx = rand_range_incl(0, len)` then `new_inst = random_instruction(rng)`, shift elements `>= ins_idx` right, increment `len`.
4. **Deletion** (if `allow_indel && len > min_length`): draw Bernoulli `rate`; if hit, draw `del_idx = rand_below(len)` (using updated `len` after Step 3!), shift elements `> del_idx` left, decrement `len`.

*(Note the exact PRNG draw sequence: `random_instruction` draws `op_idx = rand_below(10)` then `operand = spec.min_operand + rand_below(span)`!)*

---

## 4. Deterministic Cross-Language PRNG Contract (`PAL_PRNG_PCG32_V1`)

### 4.1 Investigation of CPython `random.Random` (MT19937)

Can CPython's `random.Random` be reproduced bit-for-bit in freestanding C99?
Technically possible, but **practically unsuitable as the portable C contract** because:
1. CPython uses **MT19937** (`624 * uint32_t = 2,496 B` state), consuming nearly `2.5 KiB` just for one PRNG struct.
2. CPython seeds integers via arbitrary-precision `init_by_array` and implements `shuffle` / `randrange` via `_randbelow_with_getrandbits()` bit-masking (`k = bit_length`) + `genrand_res53` (53-bit `double` assembly via integer scaling) inside C extension `_randommodule.c`. Any minor deviation in bit-extraction order or `double` conversion breaks sequence equivalence across Python versions or soft-float RV32 targets.

### 4.2 Recommended Contract: `PAL_PRNG_PCG32_V1`

Keep CPython `MT19937` as Python's M1.x historical mode (`rng_backend="mt19937"` default), and define **`PAL_PRNG_PCG32_V1`** as an **opt-in shared contract in Python and primary PRNG in C99**:

1. **Exact Seed-to-State Mapping (`pal_prng_seed(rng, uint64_t seed)`)**:
   - Feed `s = seed` through two `SplitMix64` transitions (`+ 0x9E3779B97F4A7C15ULL`, `(z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL`, `(z ^ (z >> 27)) * 0x94D049BB133111EBULL`, `z ^ (z >> 31)`):
     - Call 1 -> `init_state`
     - Call 2 -> `init_seq`
   - Apply canonical O'Neill initialization:
     ```c
     rng->state = UINT64_C(0);
     rng->inc   = (init_seq << 1U) | UINT64_C(1);
     (void)pal_prng_next_u32(rng);
     rng->state += init_state;
     (void)pal_prng_next_u32(rng);
     ```
2. **Exact Random-Draw Output Permutation (`pal_prng_next_u32(rng)`)**:
   All arithmetic strictly unsigned `uint64_t` / `uint32_t` (zero signed overflow UB):
   ```c
   uint64_t oldstate = rng->state;
   rng->state = oldstate * UINT64_C(6364136223846793005) + rng->inc;
   uint32_t xorshifted = (uint32_t)(((oldstate >> 18U) ^ oldstate) >> 27U);
   uint32_t rot = (uint32_t)(oldstate >> 59U);
   return (xorshifted >> rot) | (xorshifted << ((0U - rot) & 31U));
   ```
3. **Exact Bounded-Integer Algorithm (`pal_prng_below(rng, bound)`, `pal_prng_range_i32(rng, lo, hi)`)**:
   - If `bound <= 1U`, return `0U` immediately with **zero** RNG draws (matching Python `_randbelow_with_getrandbits(1)`).
   - Otherwise use OpenBSD/PCG32 debiased modulo rejection:
     ```c
     uint32_t threshold = (uint32_t)(0U - bound) % bound; /* (2^32 - bound) % bound */
     for (;;) {
         uint32_t r = pal_prng_next_u32(rng);
         if (r >= threshold) return r % bound;
     }
     ```
   - `pal_prng_range_i32(lo, hi)` checks `span = (int64_t)hi - (int64_t)lo + 1 <= UINT32_MAX` and returns `lo + (int32_t)pal_prng_below(rng, (uint32_t)span)`.
   - Fisher-Yates `shuffle(items, n)` iterates `for (i = n - 1; i > 0; --i) swap(items[i], items[pal_prng_below(rng, i + 1)])`.
4. **Exact Q0.32 Mutation-Probability Conversion & Bernoulli Draw**:
   - `pal_prob_thresh_from_ppm(ppm)` (`0 <= ppm <= 1,000,000`) computes:
     `thresh_q32 = ((uint64_t)ppm * UINT64_C(0x100000000) + UINT64_C(500000)) / UINT64_C(1000000)` in `[0, 2^32]`.
   - `pal_prng_bernoulli_q32(rng, thresh_q32)`: if `thresh_q32 == 0` returns `false` with **zero draws** (matching `mutation_rate == 0.0` fast path); otherwise draws one `uint32_t r = pal_prng_next_u32(rng)` and returns `((uint64_t)r < thresh_q32)`.
5. **Random-Draw Ordering Requirements**:
   - Environment init jitter (row-major `y` outer, `x` inner) -> founder open-cell choices (`idx = 0..initial_population-1`) -> per-tick `turn_order` reverse Fisher-Yates shuffle -> sequential turns (`MUTATE`/`REPRODUCE` substitution loop `0..L-1`, retry-once if `new == old`, optional insert index then `random_instruction` `(op_below(10), min_op + below(span))`, optional delete index on updated length).

---

## 5. Python / C Incompatibility Register

| Feature | Python Reference (`M1.2.2`) | Portable C99 Target (`M2.x`) | Resolution / Guard |
| --- | --- | --- | --- |
| **Default PRNG** | `random.Random` (`MT19937`) | `PAL_PRNG_PCG32_V1` (`16 B`) | Dual-mode Python backend (`mt19937` for M1.x legacy, `pcg32_v1` for C conformance) |
| **Integer Range** | Arbitrary-precision signed `int` | `int32_t` / `uint32_t` / `uint64_t` | All capacities bounded (`<= 1e6`), `uint64_t` used for cumulative `vcost`, resources, and RNG |
| **Lineage Children** | Growable `children_ids: list[int]` | Intrusive `first_child_id / next_sibling_id` | Fixed `44 B` node, exact O(1) append, bit-identical query results |
| **Mutation History** | Unbounded `list[MutationEvent]` | Fixed `mutation_count` (+ optional trace hook / fixed ring) | Simulation evolution never reads `mutation_history`; conformance compares emitted mutation events directly |
| **Diversity Metrics** | String `.signature()` `Counter` + `math.log2` | Canonical genome equality / hash table + `<math.h>` `log2` (`<= 1e-9` float tolerance) | Exact `unique_genomes` count; small FP tolerance on entropy |
| **Memory Tracking** | Modeled bytes vs CPython host heap | Modeled `MemoryAccountant` (`ASSUMED` weights) vs static `sizeof(pal_sim_t)` | Both reported distinctly; modeled bytes match Python 100% identically |
| **Wall Timing** | Host `time.perf_counter()` | Host `clock()` / RV32 `mcycle` | Explicitly excluded from differential functional equality |

## 6. Current M2 Conformance Scope

- **Historical MT19937 Results**: Python `SimulationConfig(prng_backend="MT19937")` default; unchanged M1.1/M1.2/M1.2.2 behavior (`seed=20261215`: `final_pop=64, births=200, deaths=152, mutations=277, max_gen=6, shannon=2.603 bits, vcost=103033`).
- **PCG32 V1 Results**: Separate `prng_backend="PAL_PRNG_PCG32_V1"` baseline (`seed=20261215`: `final_pop=62, births=181, deaths=135, mutations=186, max_gen=6, shannon=3.2537 bits, vcost=101232`).
- **Established Cross-Language Parity**:
  - **M2.0.2**: Shared `PAL_PRNG_PCG32_V1` PRNG primitives (`next_u32`, `below`, `range_i32`, `Q0.32` Bernoulli).
  - **M2.1.0**: Environment row-major jitter initialization, bounded organism storage, intrusive sibling-linked lineage, and founder construction (`pal_sim_init`).
  - **M2.1.1**: Transactional genome mutation (`pal_mutate_genome`, `pal_mutate_self`), substitution retry-once, operand tweak fallback/wrap, indels, fixed-capacity event buffer overflow handling, and mutation counters ([m2_mutation_conformance.md](m2_mutation_conformance.md)).
  - **M2.1.2**: Freestanding C99 VM interpreter (`pal_interp_execute_tick`), all 10 ISA opcodes (`REPRODUCE` via optional `repro_fn` hook), basal metabolic upkeep, PC wrap/skip/halt semantics, execution-budget throttling, overflow checks, `36/36` C checks, and `16/16` Python-to-C conformance fixtures ([m2_interpreter_conformance.md](m2_interpreter_conformance.md)).
  - **M2.1.3**: Full C99 asexual reproduction engine (`pal_repro_attempt`), Prepare/Commit admission, Fisher-Yates turn scheduling (`pal_prng_shuffle_u16`), row-major replenishment, deferred newborns, immediate death removal + end-of-tick compaction, pure-integer tick telemetry + separate freestanding summary layer, `21/21` repro checks (`10/10` fixtures), and `29/29` sim checks (`8/8` multi-tick scenarios covering 120-tick M1.2 Conditions A–E) ([m2_simulation_conformance.md](m2_simulation_conformance.md)).
- **Not Yet Established**: Physical Dabao silicon execution (`COM6`), hardware TRNG/BIO/USB/ReRAM runtime behavior, and multi-thousand-tick archival beyond `PAL_MAX_LINEAGE_NODES = 2048`.
