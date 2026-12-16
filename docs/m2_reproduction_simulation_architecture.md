# PALIMPSEST — M2.1.3 Reproduction Engine & Full Simulation Tick Loop Architecture

> **Milestone Status:** Implemented & verified in M2.1.3 (combined reproduction engine + full simulation orchestration per M2.1.3 authorization; see [m2_simulation_conformance.md](m2_simulation_conformance.md)). Target behavior matches [src/palimpsest/](../src/palimpsest) under `PAL_PRNG_PCG32_V1`. Physical Dabao silicon (`COM6`, TRNG, BIO, USB, ReRAM persistence) remains untouched and out of scope.

---

## 1. Phase 1 Audit: Authoritative Python Reference Behavior

All semantics below were verified directly from Python source rather than prior summaries.

### 1.1 Reproduction Semantics ([reproduction.py](../src/palimpsest/reproduction.py#L16-L130) & [environment.py](../src/palimpsest/environment.py#L155-L174))

1. **Config invariants (`ReproductionConfig`)**:
   - `reproduction_energy_threshold >= 1`, `reproduction_energy_cost >= 1`, `reproduction_energy_cost <= reproduction_energy_threshold`, `offspring_initial_energy >= 1`, `min_reproduction_age >= 0`, `0.0 <= mutation_rate <= 1.0`.
2. **Attempt entry**:
   - `parent.reproduction_attempts += 1` executes unconditionally at entry (`reproduction.py:60`).
3. **Strict failure gate ordering** (`reproduction.py:67-108`) — every failed gate increments `parent.reproduction_failures += 1`, increments `failure_reason_counts[reason]`, and returns `None`:
   1. `!parent.alive` -> `"dead"` (**0 RNG draws**)
   2. `parent.reproduced_this_tick` -> `"already_reproduced"` (**0 RNG draws**)
   3. `parent.energy < config.reproduction_energy_threshold` -> `"low_energy"` (**0 RNG draws**)
   4. `parent.age < config.min_reproduction_age` -> `"low_age"` (**0 RNG draws**)
   5. `current_population >= env.config.max_population` -> `"max_population"` (**0 RNG draws**)
      - **Critical `Simulation.step()` detail (`simulation.py:216-217, 308`)**: `current_population` is computed as `len(self.living) + len(new_children)`, where dead organisms from **earlier turns in the same tick** remain in `self.living` until post-loop compaction (`simulation.py:308`).
   6. `target_cell = env.find_reproduction_cell(parent.x, parent.y, prefer_adjacent)` -> `None` yields `"cell_full"` (**0 RNG draws**).
      - Candidate scan order (`environment.py:155-174`): collects valid resolved neighbors in `DIRECTION_DELTAS` order `(N=0, E=1, S=2, W=3)` excluding `(parent.x, parent.y)`. If `prefer_adjacent == True`, scans `[neighbors..., (parent.x, parent.y)]`; otherwise scans `[(parent.x, parent.y), neighbors...]`. Returns the first coordinate with `occupant_count < cell_capacity`.
   7. **Inherited mutation (`reproduction.py:89-97`)**:
      - Runs **after** `target_cell` succeeds, **before** `memory_check`:
        `child_genome, events = mutate_genome(parent.genome, rng, mutation_rate, min_length, max_length, tick, source="inherited")`.
      - **Consumes PRNG draws** when `mutation_rate > 0`.
   8. **Memory budget gate (`reproduction.py:99-103`, `simulation.py:221-227`)**:
      - If `memory_check(len(child_genome))` returns `False`: calls `on_memory_failure()`, records `"memory_budget"` failure, and returns `None`.
      - **Critical invariant:** `next_organism_id` is **NOT** called, `parent.energy` / `reproduction_count` / `reproduced_this_tick` are **NOT** modified, and **PRNG state advances from step 7 are preserved** (not rolled back).
      - Inside `Simulation.step()` (`simulation.py:221-227`), `check_child_mem` counts living genome lengths as `[len(o.genome) for o in self.living if o.alive] + [len(c.genome) for c in new_children]` (excluding same-tick deceased) plus `len(self.organisms)` (all cumulative lineage nodes already recorded).
   9. **ID & grid admission (`reproduction.py:105-108`)**:
      - Calls `child_id = next_organism_id()`, then `env.add_occupant(child_id, cx, cy)` (defensive `"cell_full"` guard).
   10. **Peak memory hook (`reproduction.py:110-111`, `simulation.py:237-246`)**:
       - Calls `on_memory_allocated(len(child_genome))`, which computes a transient snapshot with `living_lens = [alive in living] + [prior new_children] + [child_len]` and `total_lineage_nodes = len(self.organisms) + 1`, updating `tick_peak_mem` and `peak_memory_used_bytes` immediately **before** any subsequent organism death in the same tick.
   11. **Parent deduction & child state (`reproduction.py:113-129`)**:
       - `parent.energy -= config.reproduction_energy_cost`
       - `parent.reproduction_count += 1`
       - `parent.reproduced_this_tick = True`
       - Child initialized with: `organism_id=child_id`, `parent_id=parent.organism_id`, `energy=min(parent.max_energy, config.offspring_initial_energy)`, `max_energy=parent.max_energy`, `max_lifespan=parent.max_lifespan`, `(x, y)=(cx, cy)`, `generation=parent.generation + 1`, `birth_tick=tick`, `age=0`, `stored_resources=0`, `pc=0`, `r_sense=0`, `execution_count=0`, `virtual_cost_total=0`, `reproduction_count=0`, `reproduction_attempts=0`, `reproduction_failures=0`, `reproduced_this_tick=False`, `mutation_history=list(events)`, `alive=True`, `permanently_halted=False`.

### 1.2 Tick Execution Lifecycle ([simulation.py](../src/palimpsest/simulation.py#L188-L399) & [interpreter.py](../src/palimpsest/interpreter.py#L180-L249))

Verified exact call sequence inside `Simulation.step()`:

1. Record `tick = self.current_tick` and `consumed_before = self.env.total_resources_consumed`.
2. **Environment replenishment (`environment.py:186-200`)**: `replenished_this_tick = self.env.replenish()` iterates row-major (`y` outer, `x` inner), clamping cell increments at `max_cell_resources` (`0` RNG draws).
3. **Turn scheduling (`simulation.py:197-198`, `prng.py:167-171`)**: Copy `self.living` to `turn_order` and run `self.rng.shuffle(turn_order)` using reverse Fisher-Yates (`for i = n - 1 .. 1: j = below(i + 1); swap(turn_order[i], turn_order[j])`).
4. Initialize per-tick telemetry accumulators and `tick_peak_mem = self._snapshot_memory().total_used_bytes`.
5. **Sequential organism loop (`for org in turn_order`, `simulation.py:248-307`)**:
   - Skip if `!org.alive`.
   - Call `interpreter.execute_organism_tick(...)`:
     - Any spawned child is held in `result.spawned_children` until `execute_organism_tick` returns (`interpreter.py:195-196`).
     - Therefore, if a single organism executes `REPRODUCE` and **then `MUTATE`** in the same turn, `check_growth_mem` (`simulation.py:229-235`) evaluates `[alive in living] + [prior new_children]` and `len(self.organisms)` **before** this turn's child is appended at `simulation.py:291-294`.
     - Post-instruction energy check (`interpreter.py:244-247`) can mark `parent` dead in the same turn **after** spawning a child in `result.spawned_children`.
   - Aggregate tick execution metrics (`virtual_cost`, `attempted`, `executed`, `blocked`, `rejected`, opcode histograms, `reproduction_failures_by_reason`).
   - **Commit turn's `spawned_children` (`simulation.py:291-298`)**: append child to `new_children` and `self.organisms`, call `self.lineage.record_organism(child)`, `tick_births += 1`, update `tick_peak_mem` / `peak_memory_used_bytes`.
   - **Immediate per-turn death cleanup (`simulation.py:300-306`)**: if `!org.alive`:
     - `self.env.remove_occupant(org.organism_id, org.x, org.y)` immediately frees the spatial slot in `Cell.occupants` for subsequent turns in the same tick!
     - `self.lineage.record_death(org)` records `death_tick` and `death_cause`.
     - Increment `deaths_lifespan` (`org.death_cause == "lifespan_reached"`) or `deaths_energy` (otherwise).
6. **Survivor compaction & newborn activation (`simulation.py:308`)**:
   - `self.living = [o for o in self.living if o.alive] + new_children`.
   - Newborns **never** execute in their birth tick; they enter `living` for tick `t + 1`.
7. **End-of-tick totals, peak memory, extinction check, & metrics (`simulation.py:309-384`)**:
   - Update `total_births`, `total_deaths`, `peak_population`, `cumulative_virtual_cost`, execution totals, `total_reproduction_attempts`, `final_memory_used_bytes`, `tick_peak_mem`, `extinct_at_tick`, and `compute_tick_metrics(...)` (`metrics.py:138-250`).
   - Increment `self.current_tick += 1`.

---

## 2. Phase 2 Audit: Existing C Capabilities vs Missing Components

| Component | Existing C99 Capability | Missing for M2.1.3 |
|---|---|---|
| `pal_limits.h` / `pal_types.h` | All bounds (`PAL_MAX_POPULATION=128`, `PAL_MAX_GRID_CELLS=256`, `PAL_MAX_LINEAGE_NODES=2048`), `pal_status_t`, `pal_death_cause_t`, `pal_repro_fail_reason_t` (`0..6`), checked `u32`/`u64` math | Sufficient as-is |
| `pal_prng.h/.c` | `pal_prng_seed`, `next_u32`, `below`, `range_i32`, `prob_thresh_from_ppm`, `bernoulli_q32` | Reverse Fisher-Yates shuffle helper `pal_prng_shuffle_u16` |
| `pal_genome.h/.c` / `pal_isa.h/.c` | Fixed 130 B genome ops, all 10 opcode specs & validation | Sufficient as-is |
| `pal_env.h/.c` | Row-major jitter init, coords/toroidal resolution, `add_occupant`, `remove_occupant`, `move_occupant`, `best_neighbor_direction`, `harvest` | `pal_env_replenish`, `pal_env_find_reproduction_cell` |
| `pal_organism.h/.c` | `pal_organism_t` (84 B) with `reproduction_*` and `reproduced_this_tick` fields; `pal_organism_init_founder` | `pal_organism_init_child` |
| `pal_lineage.h/.c` | Intrusive sibling tree (`pal_lineage_node_t`, `pal_lineage_tracker_t`), `record_organism`, queries | `pal_lineage_record_death`; generation/deceased summary tracking when `org_arena` recycles dead slots |
| `pal_memory.h/.c` | `pal_slot_arena_t`, `pal_mem_accountant_t` (`snapshot`, `can_allocate_child`, `can_grow_genome`, `record_failure`) | Sufficient as-is |
| `pal_mutate.h/.c` | Transactional `pal_mutate_genome` (`source=inherited`), `pal_mutate_self`, `pal_mutate_apply_counters` | Sufficient as-is |
| `pal_interp.h/.c` | Full 10-opcode VM `pal_interp_execute_tick`, `pal_exec_cost_profile_t`, `pal_exec_result_t`, `pal_interp_hooks_t` (`repro_fn`, `growth_check_fn`, `on_mem_fail_fn`) | Needs live hook implementations wired by `pal_simulation.c` via `pal_repro.c` |
| `pal_repro.h/.c` | **Does not exist** (`PAL_REPRO_FAIL_*` enum already in `pal_types.h`) | Complete C reproduction engine & hook adapter |
| `pal_metrics.h/.c` | **Does not exist** | `pal_tick_metrics_t`, `pal_run_summary_t`, diversity/length/median helpers |
| `pal_simulation.h/.c` | `pal_sim_config_t` (partial: missing repro & exec profile), `pal_sim_t` (`org_arena`, `genome_arena`, `living_slots`), `pal_sim_init` | Extend `pal_sim_config_t` / `pal_sim_t`; implement `pal_sim_step`, `pal_sim_run` |

---

## 3. Exact C99 Reproduction Contract & Prepare/Commit Transaction (`pal_repro.h/.c`)

### 3.1 Configuration, Hook, & Result Types
```c
typedef struct {
    int32_t  reproduction_energy_threshold;
    int32_t  reproduction_energy_cost;
    int32_t  offspring_initial_energy;
    uint32_t min_reproduction_age;
    uint64_t mutation_rate_q32; /* PAL_Q32_ONE scale matching pal_mutate_config_t */
    uint16_t min_genome_length;
    uint16_t max_genome_length;
    uint8_t  _pad[4];
} pal_repro_config_t;
```
Validation rules (`pal_repro_config_validate`):
- `reproduction_energy_threshold >= 1`, `reproduction_energy_cost >= 1`, `reproduction_energy_cost <= reproduction_energy_threshold`, `offspring_initial_energy >= 1`, `offspring_initial_energy <= PAL_MAX_ENERGY_VAL`, `mutation_rate_q32 <= PAL_Q32_ONE`, `PAL_MIN_GENOME_LEN <= min_genome_length <= max_genome_length <= PAL_MAX_GENOME_LEN`.

### 3.2 Prepare / Commit Transaction Model (All Failure Validation Before Irreversible State Mutation)

To guarantee zero orphaned organisms, zero orphaned cell occupants, and exact Python PRNG parity under fixed-capacity C storage, reproduction executes strictly in two phases:

#### Prepare Phase (Reversible/Read-Only Checks Before Any Structural Admission)
1. **Argument & config validation**: Validate all non-NULL pointers, `pal_repro_config_t`, `parent`, `parent_genome`, `env->config`, and `rng`. Invalid arguments return `PAL_ERR_NULL_ARG` / `PAL_ERR_INVALID_ARG` / `PAL_ERR_GENOME_LENGTH` with **0 PRNG draws** and **0 state changes**.
2. **Attempt entry**: Increment `parent->reproduction_attempts` (checked via `pal_u32_add_checked`).
3. **Eligibility & population gates 1–5 (0 RNG draws)**: Any failure increments `parent->reproduction_failures`, increments `failure_reason_counts[reason]`, sets `*out_spawned = 0`, and returns `PAL_OK`:
   - `parent->alive == 0` -> `PAL_REPRO_FAIL_DEAD` (`0`)
   - `parent->reproduced_this_tick != 0` -> `PAL_REPRO_FAIL_ALREADY_REPRODUCED` (`1`)
   - `parent->energy < cfg->reproduction_energy_threshold` -> `PAL_REPRO_FAIL_LOW_ENERGY` (`2`)
   - `parent->age < cfg->min_reproduction_age` -> `PAL_REPRO_FAIL_LOW_AGE` (`3`)
   - `current_population >= env->config.max_population` -> `PAL_REPRO_FAIL_MAX_POPULATION` (`4`)
4. **Target-cell lookup — Gate 6 (0 RNG draws)**:
   - Call `pal_env_find_reproduction_cell(env, parent->grid_x, parent->grid_y, prefer_adjacent, &cx, &cy)`.
   - If no open cell (`occupant_count < cell_capacity`) exists among candidates, record `PAL_REPRO_FAIL_CELL_FULL` (`5`), set `*out_spawned = 0`, return `PAL_OK`.
5. **Inherited genome mutation (CONSUMES RNG when `mutation_rate_q32 > 0`)**:
   - Run `pal_mutate_genome(parent_genome, &mcfg, rng, &work_child_genome, &mres, ...)` with `source = PAL_MUT_SOURCE_INHERITED`, `allow_indel = 1` into stack-local `work_child_genome` and stack-local staging buffers.
   - Structural C capacity checks (`org_arena`, `genome_arena`, `lineage`) MUST **NOT** happen before this step; reordering them ahead of mutation would diverge from Python's PRNG draw stream whenever a child genome triggers `memory_budget` failure or mutation draws.
6. **Modeled memory admission — Gate 7 (0 RNG draws)**:
   - If `hooks->memory_check_fn != NULL && !hooks->memory_check_fn(work_child_genome.length, hooks->user_ctx)`:
     - Call `hooks->on_mem_fail_fn(hooks->user_ctx)` (increments `memory_accountant.allocation_failures`).
     - Record `PAL_REPRO_FAIL_MEMORY_BUDGET` (`6`), increment `parent->reproduction_failures`, set `*out_spawned = 0`, and return `PAL_OK`.
     - **Critical invariant:** `next_organism_id`, `parent->energy`, `parent->reproduction_count`, `parent->reproduced_this_tick`, `env`, `org_arena`, `genome_arena`, and `lineage` remain untouched, while **PRNG advances from Step 5 are preserved** identically to Python.
7. **Fixed C structural capacity & overflow pre-validation (0 RNG draws)**:
   - Verify BEFORE any irreversible commit change:
     - `hooks->can_admit_structural_fn` (or direct capacity args): `org_arena` has >= 1 free slot, `genome_arena` has >= 1 free slot, and `lineage_count + pending_births < PAL_MAX_LINEAGE_NODES`.
     - Cell `(cx, cy)` still has `(uint16_t)cell->occupant_count < env->config.cell_capacity`.
     - `parent->generation < UINT32_MAX`, `parent->reproduction_count < UINT32_MAX`, and `*next_organism_id < INT32_MAX`.
   - If ANY structural capacity or counter limit fails here: abort Prepare cleanly returning **`PAL_ERR_CAPACITY`** (or `PAL_ERR_OVERFLOW`) with **zero child ID consumed, zero arena slots leased, zero cell occupancy change, zero lineage mutation, and zero parent energy deduction** (Rollback-free by construction).

#### Commit Phase (Infallible Once Prepare Succeeds)
1. Reserve `child_org_slot` (`org_arena`) and `child_genome_slot` (`genome_arena`), copying `work_child_genome` into `genomes[child_genome_slot]`.
2. Allocate `child_id = (*next_organism_id)++`.
3. Add `(child_id, child_org_slot)` to target cell `(cx, cy)` via `pal_env_add_occupant`.
4. Invoke `hooks->on_mem_allocated_fn(work_child_genome.length, hooks->user_ctx)` immediately so transient intra-tick peak memory reflects the newborn before any later death in the same tick.
5. Deduct `parent->energy -= cfg->reproduction_energy_cost`, increment `parent->reproduction_count++`, and set `parent->reproduced_this_tick = 1`.
6. Initialize child via `pal_organism_init_child(...)` (`generation = parent->generation + 1`, `birth_tick = tick`, `energy = min(parent->max_energy, cfg->offspring_initial_energy)`, `inherited_mutation_count = mres.events_emitted`, `mutation_count = mres.events_emitted`).
7. Commit child lineage (directly via `pal_lineage_record_organism` in standalone mode, or right after `pal_interp_execute_tick` returns in `pal_sim_step` so same-turn `REPRODUCE`+`MUTATE` matches Python, knowing Prepare already reserved lineage headroom) and forward any buffered mutation events / callbacks.

---

## 4. Exact Full Tick Contract, RNG Sequencing, & Lineage Exhaustion (`pal_sim_step` / `pal_sim_run`)

### 4.1 Exact Tick Sequence
1. **Preconditions & Init**: Require `sim->initialized == 1` and `sim->lineage_capacity_exhausted == 0`. Record `tick = sim->current_tick`, `consumed_before = sim->env.total_resources_consumed`, and initial `tick_peak_mem`. Zero tick accumulators (`tick_births`, `deaths_energy`, `deaths_lifespan`, `tick_virtual_cost`, `new_children_count`, `tick_repro_failures[7]`, opcode counts).
2. **Replenish**: `pal_env_replenish(&sim->env, &replenished_this_tick)` (row-major `y` outer, `x` inner; **0 RNG draws**).
3. **Shuffle (`turn_order`)**: Copy `sim->living_slots[0 .. sim->living_count - 1]` into `sim->turn_order_scratch[]`; run `pal_prng_shuffle_u16(&sim->rng, sim->turn_order_scratch, turn_count)` (reverse Fisher-Yates). Note `new_children_count = 0`.
4. **Organism Execution Loop** (`for i = 0 .. turn_count - 1`):
   - `slot = sim->turn_order_scratch[i]`, `org = &sim->organisms[slot]`, `gen = &sim->genomes[org->genome_slot]`.
   - If `org->alive == 0`, `continue`.
   - Reset `turn_pending_child_slot = PAL_INVALID_SLOT`.
   - Invoke `pal_interp_execute_tick(&icfg, exec_profile_ptr, org, gen, &sim->env, &sim->rng, tick, &hooks, &exec_res)`.
     - **If `st == PAL_ERR_CAPACITY` (lineage exhaustion hit in `repro_fn` Prepare Phase):** abort loop immediately without running Commit Phase (zero orphaned child/env/lineage, zero parent energy deduction), set `sim->lineage_capacity_exhausted = 1` and `sim->lineage_exhausted_tick = tick`, and return `PAL_ERR_CAPACITY` **without advancing `sim->current_tick`** (see §4.3).
   - **4a. Commit Pending Child** (if `turn_pending_child_slot != PAL_INVALID_SLOT`):
     - Append `turn_pending_child_slot` to `sim->new_children_slots[new_children_count++]`.
     - Call `pal_lineage_record_organism(&sim->lineage, child, child_gen->length)`.
     - Increment `tick_births++`.
     - Re-snapshot memory including `new_children` and update `tick_peak_mem` + `sim->peak_memory_used_bytes`.
   - **4b. Immediate Death Cleanup** (if `org->alive == 0`):
     - `pal_env_remove_occupant(&sim->env, org->organism_id, org->grid_x, org->grid_y)` (frees cell capacity immediately for later turns in the same tick).
     - `pal_lineage_record_death(&sim->lineage, org)` (records `death_tick` and `death_cause`).
     - Increment `deaths_lifespan` (`PAL_DEATH_LIFESPAN_REACHED`) or `deaths_energy` (`PAL_DEATH_ENERGY_EXHAUSTED`).
   - Accumulate integer tick execution totals and histograms.
5. **Survivor Compaction & Newborn Deferral**:
   - Compact `sim->living_slots[]` in order: keep slots where `organisms[slot].alive != 0`; for dead slots, flush scalar deceased accumulators (`deceased_count++`, `deceased_age_sum += org->age`, `total_mutations_deceased += org->mutation_count`) and free both `org_arena` (`slot`) and `genome_arena` (`org->genome_slot`).
   - Append `sim->new_children_slots[0 .. new_children_count - 1]` to `sim->living_slots[]` and update `sim->living_count`.
6. **End-of-Tick Totals & Pure-Integer Metrics Update**:
   - Update cumulative run counters (`total_births`, `total_deaths`, `peak_population`, `cumulative_virtual_cost`, `total_instructions_*`, `total_execution_throttles`, `total_reproduction_attempts`, `total_reproduction_failures_by_reason`).
   - Take end-of-tick memory snapshot (`final_memory_used_bytes`, `tick_peak_mem`, `peak_memory_used_bytes`).
   - Set `extinct_at_tick = tick` (if `living_count == 0 && has_extinct == 0`).
   - Populate pure-integer `pal_tick_metrics_t` (no floating-point ops inside `pal_sim_step`).
   - Increment `sim->current_tick += 1`.

### 4.2 Deterministic Random-Draw Order Contract (Across Full Tick)

| Phase / Operation | Consumes PRNG? | Exact Draw Sequence & Rejection / Failure Behavior |
|---|---|---|
| `pal_env_replenish()` | **No** (`0` draws) | Deterministic row-major scan; RNG untouched |
| `pal_prng_shuffle_u16()` | **Yes** (`n - 1` calls to `below` for `n >= 2`; `0` draws if `n <= 1`) | For `i = n - 1` down to `1`: `j = pal_prng_below(rng, i + 1)` (unbiased debiased rejection sampling consumes extra `u32` words only on actual rejection) |
| Non-stochastic opcodes (`NOOP`, `SENSE`, `MOVE`, `GATHER`, `METABOLIZE`, `SKIP_IF`, `WAIT`, `HALT`) | **No** (`0` draws) | VM state & environment only; RNG untouched |
| `MUTATE(mode)` | **Yes** | `pal_mutate_self` per `m2_mutation_conformance.md`; `0` draws only on invalid args or `growth_check` does NOT happen before mutation |
| `REPRODUCE` Gates 1–6 (`dead`, `already_reproduced`, `low_energy`, `low_age`, `max_population`, `cell_full`) | **No** (`0` draws) | Any failure returns before `pal_mutate_genome`; RNG untouched |
| `REPRODUCE` Step 5 (`pal_mutate_genome`, `source=inherited`) | **Yes** (`0` draws if `mutation_rate_q32 == 0`) | Locus sub `0..orig_len-1` (retry-once `if new == old`), optional insert `(range_i32(0, cur_len), random_instruction)`, optional delete `below(cur_len)` |
| `REPRODUCE` Gate 7 (`memory_budget` failure) | **No** extra draws (Step 5 draws **kept!**) | Rejects admission **after** `pal_mutate_genome`; RNG remains at exact post-mutation `(state, inc)` for subsequent turns |
| `REPRODUCE` Step 7 Structural Check & Commit Phase (`PAL_ERR_CAPACITY` or success) | **No** (`0` draws) | Structural capacity failure aborts before Commit; success commits without consuming RNG |

### 4.3 Lineage Capacity Exhaustion Policy (`PAL_MAX_LINEAGE_NODES = 2048`)
- `PAL_MAX_LINEAGE_NODES = 2048` is a compile-time structural cap in `pal_limits.h` (not present in Python).
- **Never discard or overwrite lineage nodes**, and **never misclassify C lineage exhaustion as Python `memory_budget` or `max_population`**.
- When `sim->lineage.count + new_children_count >= PAL_MAX_LINEAGE_NODES` is encountered at `pal_repro_attempt` Prepare Step 7:
  - Prepare fails cleanly with `PAL_ERR_CAPACITY` before Commit (so **zero orphaned child organisms, zero grid occupancy leaks, and zero parent energy deductions** occur for that failed birth).
  - `pal_sim_step` stops immediately without incrementing `sim->current_tick`, sets `sim->lineage_capacity_exhausted = 1U` and `sim->lineage_exhausted_tick = tick` (`sim->ticks_executed` reflects only completed ticks prior to the failure, though earlier organisms in `turn_order` during that partial tick already executed).
  - Experiment runners and `pal_run_summary_t` report `status = PAL_ERR_CAPACITY`, `lineage_capacity_exhausted = 1`, `lineage_exhausted_tick`, and `lineage_nodes_recorded = PAL_MAX_LINEAGE_NODES`, preventing truncated runs from being treated as full parity baselines.

---

## 5. Metrics Architecture & Proposed C Module Boundaries

### 5.1 Metrics Separation Policy (No `-lm` in Core Tick Loop)
- **`pal_sim_step` and `pal_sim_run` are 100% integer/fixed-width (`uint32_t`, `int32_t`, `uint64_t`)**: zero `float`/`double` computations and zero `<math.h>` (`-lm`) dependency inside the simulation loop.
- **Core Integer Tick Telemetry (`pal_tick_metrics_t`)**: Records exact integer ecology/compute observables (`tick`, `population`, `births`, `deaths`, `deaths_by_energy`, `deaths_by_lifespan`, `energy_sum`, `median_energy_x2` or exact integer sorted list/quartiles, `genome_length_min`, `genome_length_max`, `genome_length_sum`, `genome_length_distribution[PAL_MAX_GENOME_LEN + 1]`, `unique_genomes`, `living_age_sum`, `deceased_count_total`, `deceased_age_sum_total`, `max_generation_living`, `max_lineage_depth`, `instruction_counts[10]`, `tick_virtual_cost`, `cumulative_virtual_cost`, `resources_consumed_tick`, `resources_replenished_tick`, `total_env_resources`, `memory_used_bytes`, `peak_memory_used_bytes_tick`, `memory_allocation_failures_cumulative`, `execution_budget_*`, `instructions_*`, `throttled_instruction_counts_tick[10]`, `energy_rejected_instruction_counts_tick[10]`, `reproduction_attempts_tick`, `reproduction_successes_tick`, `reproduction_failures_by_reason_tick[7]`, plus `unique_genome_counts[PAL_MAX_POPULATION]` / sorted counts for exact downstream entropy computation).
- **Separate Optional Derived Summary Functions (`pal_metrics_summary.h/.c` or host driver)**:
  - **Current-population summaries** (computed from one `pal_tick_metrics_t` + living genome multiplicity array): `mean_energy`, `median_energy`, `mean_genome_length`, `genetic_diversity_ratio`, `shannon_diversity` (bits via `log2`), `mean_age_living`, `execution_budget_utilization`, `memory_utilization`, `mean_virtual_cost_per_organism`.
  - **Cumulative-history summaries** (computed from `pal_run_summary_t`, cumulative deceased accumulators, `pal_lineage_tracker_t`, and per-tick history): `mean_lifespan_deceased`, `mean_execution_budget_utilization`, `mean_virtual_cost_per_organism_tick`, `mean_virtual_cost_per_organism_lifetime`, `GenerationSummary` cohorts.

### 5.2 Proposed C Module Boundaries
- **M2.1.3-A (Reproduction Engine Only):**
  - **Extend `pal_env.h/.c`**: `pal_env_find_reproduction_cell(...)`
  - **Extend `pal_organism.h/.c`**: `pal_organism_init_child(...)`
  - **Extend `pal_lineage.h/.c`**: `pal_lineage_record_death(...)`
  - **New `pal_repro.h/.c`**: `pal_repro_config_t`, `pal_repro_hooks_t`, `pal_repro_result_t`, `pal_repro_attempt(...)`
- **M2.1.3-B / C (Full Tick Loop, Metrics, & Macro Conformance):**
  - **Extend `pal_prng.h/.c`**: `pal_prng_shuffle_u16(...)`
  - **Extend `pal_env.h/.c`**: `pal_env_replenish(...)`
  - **New `pal_metrics.h/.c`** (+ optional `pal_metrics_summary` float helper): `pal_tick_metrics_t`, `pal_run_summary_t`
  - **Extend `pal_simulation.h/.c`**: add `reproduction`, `execution_profile`, scratch arrays, deceased/cumulative accumulators, `lineage_capacity_exhausted` state, `pal_sim_step`, `pal_sim_run`

---

## 6. Memory, Arena & Transactional Rollback Invariants

1. **Mid-Tick Arena Bound Guarantee**: Dead organisms retain `org_arena` / `genome_arena` slots (and `living_slots[]` membership) until Step 5 survivor compaction, while `current_pop = living_count + new_children_count < env.config.max_population <= PAL_MAX_POPULATION`. Therefore, total active slots during any tick never exceed `max_population <= 128`, eliminating slot-reuse hazards inside `turn_order` or `new_children_slots`.
2. **Deceased Telemetry Preservation Across Slot Reclamation**: Because `org_arena` frees dead slots at Step 5 compaction (`128` active slots vs `2048` lineage nodes), `pal_sim_t` accumulates scalar `deceased_count`, `deceased_age_sum`, and `total_mutations_deceased` so `mean_lifespan_deceased`, `total_mutations`, and `max_generation_reached` remain exact beyond `128` cumulative births.
3. **Rollback-Free Transaction by Prepare/Commit**: All capacity checks (`org_arena`, `genome_arena`, `lineage`, cell capacity, counter overflow) occur in Prepare Phase Step 7 before Commit Phase (`next_organism_id++`, `env_add_occupant`, `parent->energy -= cost`).
4. **Physical SRAM Headroom**: `pal_sim_t` is currently `133,688 B`; adding tick/summary/scratch fields keeps static BSS `< 7%` of Unicorn/Dabao's `2,097,152 B` (`0x200000`) SRAM mapped in [link_emu.ld](../c_runtime/platform/rv32_emu/link_emu.ld).

---

## 7. Conformance Strategy & Conditions A–E Feasibility

### 7.1 Conditions A–E Capacity Audit ([run_m12_experiments.py](../experiments/run_m12_experiments.py#L74-L172))
All 5 Conditions (**A, B, C, D, E**) fit cleanly within existing `pal_limits.h` bounds (`10x10 <= 16x16`, `cell_cap=3 <= 8`, `max_pop=64 <= 128`, `max_genome=64`, `max_insns=16 <= 32`, `120` ticks yielding `~128–191` mean births `<< 2048` lineage cap). All 5 conditions can run faithfully in C99 under `PAL_PRNG_PCG32_V1`.

### 7.2 Multi-Tick Differential Fixture Suite
Extend RV32 Unicorn + Python conformance (`PAL_PRNG_PCG32_V1`) comparing integer/state/PRNG fields bit-for-bit (`==`) and optional derived summaries (`<= 1e-9` tolerance) across:
1. Successful asexual reproduction (`prefer_adjacent = 0` vs `1`, deferred newborn execution).
2. All 7 failure gates + `memory_budget` failure preserving `mutate_genome` RNG draws.
3. Same-tick `max_population` saturation with concurrent earlier-turn death (`living_count + new_children_count`).
4. Same-tick `REPRODUCE` followed by `MUTATE` inside the same parent turn.
5. Transient intra-tick memory peak before parent post-repro energy death.
6. Structural `PAL_ERR_CAPACITY` abortion on `PAL_MAX_LINEAGE_NODES` exhaustion with zero orphaned state.
7. 120-tick `seed=20261215` differential runs across Conditions **A, B, C, D, E**.

---

## 8. Phased Implementation Plan (`M2.1.3-A` / `B` / `C`)

- **M2.1.3-A — Reproduction Engine & Supporting Primitives**: `pal_repro.h/.c`, `pal_env_find_reproduction_cell`, `pal_organism_init_child`, `pal_lineage_record_death`, standalone reproduction unit tests, and RV32 Python/C reproduction fixtures. (Detailed in `M2.1.3-A Implementation Contract` below.)
- **M2.1.3-B — Full Simulation Tick Loop & Integer Metrics**: `pal_prng_shuffle_u16`, `pal_env_replenish`, `pal_metrics.h/.c` (core integer metrics + separate summary helper), extended `pal_simulation.h/.c` (`pal_sim_step`, `pal_sim_run`), and multi-tick differential conformance fixtures.
- **M2.1.3-C — Macro Conformance Sweep & Closeout**: Multi-seed sweep across Conditions A–E in `BaochipRig`, full regression verification across M1.x and M2.0–M2.1.2 baselines, and final closeout documentation.

---

## M2.1.3-A Implementation Contract

### Scope Boundary (Strictly Enforced)
- **IN SCOPE:** `pal_repro.h/.c`, `pal_env_find_reproduction_cell` ([pal_env.h](../c_runtime/include/palimpsest/pal_env.h)/.c), `pal_organism_init_child` ([pal_organism.h](../c_runtime/include/palimpsest/pal_organism.h)/.c), `pal_lineage_record_death` ([pal_lineage.h](../c_runtime/include/palimpsest/pal_lineage.h)/.c), standalone C unit tests (`test_repro.c`), and Python/C RV32 reproduction conformance runner (`run_repro_conformance_emu.py`).
- **OUT OF SCOPE:** Full turn scheduler, `pal_prng_shuffle_u16`, `pal_env_replenish`, `pal_metrics.h/.c`, full `pal_sim_step` / `pal_sim_run`, COM6/hardware access, TRNG, BIO, ReRAM, and modifying `dabao-sdk` or Python reference semantics.

### Files & Exact Function Responsibilities

1. **[pal_env.h](../c_runtime/include/palimpsest/pal_env.h) / [pal_env.c](../c_runtime/src/pal_env.c)**
   - `bool pal_env_find_reproduction_cell(const pal_environment_t *env, uint16_t parent_x, uint16_t parent_y, bool prefer_adjacent, uint16_t *out_x, uint16_t *out_y);`
     - Scans `(N=0, E=1, S=2, W=3)` resolved via `pal_env_resolve_coords`, skipping `(parent_x, parent_y)`.
     - If `prefer_adjacent`: tests resolved neighbors in `0..3` order first, then `(parent_x, parent_y)`.
     - Else: tests `(parent_x, parent_y)` first, then resolved neighbors in `0..3` order.
     - Returns `true` and sets `*out_x, *out_y` on first cell satisfying `pal_env_can_place`, else `false`. Consumes `0` RNG draws.

2. **[pal_organism.h](../c_runtime/include/palimpsest/pal_organism.h) / [pal_organism.c](../c_runtime/src/pal_organism.c)**
   - `pal_status_t pal_organism_init_child(pal_organism_t *org, int32_t organism_id, int32_t parent_id, uint16_t genome_slot, int32_t initial_energy, int32_t max_energy, uint32_t max_lifespan, uint16_t x, uint16_t y, uint32_t generation, uint32_t birth_tick, uint16_t inherited_mutation_count);`
     - Validates `organism_id > 0`, `parent_id > 0`, `genome_slot != PAL_INVALID_SLOT`, `1 <= initial_energy <= max_energy <= PAL_MAX_ENERGY_VAL`, `max_lifespan >= 1`.
     - Initializes all fields matching `Organism` defaults (`age=0, stored_resources=0, pc=0, r_sense=0, execution_count=0, virtual_cost_total=0, reproduction_*=0, alive=1, permanently_halted=0, death_tick=0, death_cause=PAL_DEATH_NONE`, `mutation_count = inherited_mutation_count`).

3. **[pal_lineage.h](../c_runtime/include/palimpsest/pal_lineage.h) / [pal_lineage.c](../c_runtime/src/pal_lineage.c)**
   - `pal_status_t pal_lineage_record_death(pal_lineage_tracker_t *tracker, const pal_organism_t *org);`
     - Looks up `org->organism_id`; if `org->alive == 0` and node exists, sets `node->alive = 0`, `node->death_tick = org->death_tick`, `node->death_cause = org->death_cause`. Does not fail if organism not alive check matches Python `LineageTracker.record_death`.

4. **`pal_repro.h` / `pal_repro.c`**
   - Types:
     - `pal_repro_config_t` (`reproduction_energy_threshold`, `reproduction_energy_cost`, `offspring_initial_energy`, `min_reproduction_age`, `mutation_rate_q32`, `min_genome_length`, `max_genome_length`, `_pad[4]`)
     - `pal_repro_hooks_t`: `bool (*memory_check_fn)(uint16_t child_len, void *user_ctx)`, `void (*on_mem_fail_fn)(void *user_ctx)`, `void (*on_mem_allocated_fn)(uint16_t child_len, void *user_ctx)`, `pal_mutation_event_buf_t *mutation_events`, `pal_mutation_event_cb_t mutation_cb`, `void *user_ctx`
     - `pal_repro_result_t`: `uint8_t spawned`, `uint8_t failed`, `uint8_t fail_reason` (`pal_repro_fail_reason_t`), `uint8_t _pad`, `int32_t child_id`, `uint16_t child_x`, `uint16_t child_y`, `uint16_t child_org_slot`, `uint16_t child_genome_slot`, `pal_mutate_result_t mutate_result`
   - Functions:
     - `void pal_repro_config_default(pal_repro_config_t *cfg);`
     - `pal_status_t pal_repro_config_validate(const pal_repro_config_t *cfg);`
     - `void pal_repro_result_zero(pal_repro_result_t *res);`
     - `pal_status_t pal_repro_attempt(...)`: implements the exact Prepare / Commit contract in §3.2 using caller-supplied `org_arena`, `genome_arena`, `organisms_base`/`genomes_base` (or direct slot allocator/lineage parameters), optional `lineage_tracker` + `pending_births_in_tick`, `next_organism_id`, `failure_reason_counts[PAL_NUM_REPRO_FAIL_REASONS]`, and `hooks`.

### Ordering & Structural Invariants Verified by M2.1.3-A Tests (`test_repro.c` & `run_repro_conformance_emu.py`)
- Invalid arguments / invalid `pal_repro_config_t` preserve `parent`, `env`, `rng`, `next_organism_id`, and `arenas` untouched.
- Every gate (`DEAD`, `ALREADY_REPRODUCED`, `LOW_ENERGY`, `LOW_AGE`, `MAX_POPULATION`, `CELL_FULL`) increments `parent->reproduction_attempts`, `parent->reproduction_failures`, and `failure_reason_counts[reason]` while leaving `rng` and `next_organism_id` unchanged.
- `prefer_adjacent = 0` prefers `(parent_x, parent_y)` before N/E/S/W; `prefer_adjacent = 1` prefers N/E/S/W before `(parent_x, parent_y)`, including toroidal wrap and out-of-bounds edges.
- `MEMORY_BUDGET` rejection runs **after** `pal_mutate_genome` and **preserves `rng` advancement** while burning zero organism IDs, zero arena slots, and zero parent energy (`on_mem_fail_fn` called once).
- Structural exhaustion (`org_arena` full, `genome_arena` full, or `lineage->count + pending_births >= PAL_MAX_LINEAGE_NODES`) is caught at Prepare Step 7 returning `PAL_ERR_CAPACITY` with zero Commit side effects (no ID allocated, no cell occupant added, parent energy/count unchanged).
- Successful admission verifies `on_mem_allocated_fn` fires before return, `parent->energy -= cost`, `reproduced_this_tick = 1`, `child` placed in target cell, child fields (`generation = parent.gen + 1`, `birth_tick`, clamped energy, `inherited_mutation_count == events_emitted`), `pal_lineage_record_organism`, and `pal_lineage_record_death` sibling/depth consistency.
- Cross-language RV32 fixtures run in `BaochipRig` matching Python `attempt_reproduction` (`PAL_PRNG_PCG32_V1`) bit-for-bit on post-attempt parent, child, cell occupancy, genome, failure histograms, mutation events, `next_organism_id`, and `rng (state, inc)`.

### Acceptance Criteria for M2.1.3-A
1. Clean zero-warning RV32 compile (`build_rv32.ps1 -Clean`).
2. New `test_repro.elf` + `run_repro_conformance_emu.py` pass 100% in `BaochipRig` with `0` emulator violations.
3. All prior suites remain unchanged and green: `140/140` foundation, `35/35` state, `29/29` mutation, `36/36` interpreter, `57/57` Python `pytest`, plus unchanged `MT19937` & `PCG32` baselines.
4. Zero `pal_sim_step`, turn-scheduler, COM6, or SDK edits.

---

## 9. Resolved Decisions & Remaining Open Implementation Details

### Decisions Finalized (1–5)
1. **Metrics Architecture (Resolved):** `pal_sim_step` and `pal_sim_run` remain 100% integer/fixed-width with zero `-lm` dependency; statistical summaries (`shannon_diversity`, means, medians, utilization ratios, cohort histories) live in separate opt-in summary helpers operating on `pal_tick_metrics_t` (current population) and `pal_run_summary_t` / `pal_lineage_tracker_t` (cumulative history).
2. **Lineage Capacity Policy (Resolved):** Exhausting `PAL_MAX_LINEAGE_NODES = 2048` fails cleanly at Prepare Step 7 (`PAL_ERR_CAPACITY`) with zero partial commit/orphans, halts `pal_sim_step` without advancing `current_tick`, marks `lineage_capacity_exhausted = 1` + `lineage_exhausted_tick`, and reports structural truncation explicitly.
3. **Random-Draw Ordering (Resolved):** Exact order frozen (`env.replenish` [0] -> reverse Fisher-Yates `shuffle` -> turn-order execution -> `REPRODUCE` Gates 1–6 [0] -> inherited `mutate_genome` [RNG] -> `memory_budget` failure keeps RNG advancement -> structural check/Commit [0]).
4. **Reproduction Prepare / Commit Invariants (Resolved):** All fallible gates and fixed C capacity/overflow checks execute before any irreversible ID, slot, grid, lineage, or parent-energy mutation.
5. **M2.1.3-A Narrow Scope (Resolved):** Limited strictly to `pal_repro.h/.c`, supporting env/organism/lineage helpers, and RV32 reproduction conformance tests (without scheduler or `pal_sim_step`).

### Remaining Open Questions (For M2.1.3-B)
1. Whether C `pal_run_summary_t` needs bounded per-generation `GenerationSummary` arrays (`generation_summaries`) in addition to cumulative scalar deceased totals (`deceased_count`, `deceased_age_sum`, `total_mutations_all_orgs`).
2. Whether `pal_sim_config_t` extension appends reproduction/execution-profile fields via a backward-compatible default initializer so `test_runtime_state.c` (`35/35`) continues passing unchanged.
