# PALIMPSEST — M2.1.2 C Interpreter Engine & Cross-Language Conformance

> **Scope Boundary:** This document specifies and verifies **single-organism VM interpreter execution conformance** ([pal_interp.h](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/include/palimpsest/pal_interp.h), [pal_interp.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_interp.c), and environment execution helpers in [pal_env.h](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/include/palimpsest/pal_env.h) / [pal_env.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_env.c)) against [interpreter.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/interpreter.py) under `PAL_PRNG_PCG32_V1`. Full reproduction gating, population turn scheduling, full multi-organism simulation loop, and physical Dabao hardware behaviors remain out of scope for M2.1.2.

---

## 1. Interpreter Architecture & Execution Order

Derived directly from [interpreter.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/interpreter.py), [environment.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/environment.py), [instruction_set.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/instruction_set.py), [organism.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/organism.py), and [substrate.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/substrate.py):

- **Core entrypoint**: `pal_interp_execute_tick(cfg, exec_profile, org, genome, env, rng, tick, hooks, out_result)` in [pal_interp.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_interp.c#L145-L500).
- **Zero hidden globals / heap**: Operates strictly on caller-supplied structs (`pal_interp_config_t`, optional `pal_exec_cost_profile_t`, `pal_organism_t`, `pal_genome_t`, `pal_environment_t`, `pal_prng_t`, optional `pal_interp_hooks_t`) and populates `pal_exec_result_t`.
- **Execution order**:
  1. **Pre-execution validation**: Validate non-null arguments, `pal_interp_config_t` (`max_instructions_per_tick` in `[1, PAL_MAX_INSNS_PER_TICK]`, `min_genome_length >= 1`, `max_genome_length <= 64`, `basal_metabolic_cost >= 0`, `reproduction_energy_threshold >= 1`), optional `pal_exec_cost_profile_t`, `env->config`, `pal_organism_t`, alive flag (`!alive` returns `PAL_OK` immediately with zero energy/age mutation), `(grid_x, grid_y)` inside `env`, `pal_genome_t`, and optional `hooks->mutation_events` buffer (`count <= capacity`, non-null `events` when `capacity > 0`) **before** modifying organism or environment state.
  2. **Per-tick reset**: Reset `org->reproduced_this_tick = 0` only after all pre-execution checks succeed.
  3. **Basal metabolic upkeep**: If `basal_metabolic_cost > 0`: if `org->energy <= basal_metabolic_cost`, set `org->energy = 0`, kill organism with `PAL_DEATH_ENERGY_EXHAUSTED` at `tick`, and return immediately (`instructions_attempted == 0`, no age increment). Else `org->energy -= basal_metabolic_cost`.
  4. **Bounded instruction loop** (skipped if `org->permanently_halted != 0`):
     - `budget = cfg->max_instructions_per_tick`; while `budget > 0 && org->alive && !org->permanently_halted`:
     - Wrap `if (org->pc >= genome->length) org->pc %= genome->length`.
     - Fetch and validate `genome->code[org->pc]`.
     - Checked integer overflow on `res.virtual_cost + vcost`, `org->virtual_cost_total + vcost`, and `org->execution_count + 1` via `pal_u32_add_checked` **before** incrementing attempt counters or deducting decode energy.
     - Increment `res.instructions_attempted`.
     - **Virtual execution-budget throttle**: if `exec_profile && exec_profile->has_virtual_budget && (res.virtual_cost + vcost > exec_profile->virtual_budget_per_tick)`, set `res.throttled_by_execution_budget = 1`, increment `res.instructions_blocked_by_budget` and `res.throttled_instruction_counts[opcode]`, and `break` (**no PC advance, no instruction energy deducted**).
     - **Decode energy check**: if `org->energy < spec->energy_cost`, increment `res.instructions_rejected_by_energy` and `res.energy_rejected_instruction_counts[opcode]`, set `org->energy = 0`, kill with `PAL_DEATH_ENERGY_EXHAUSTED`, and `break`.
     - **Commit decode**: `org->energy -= spec->energy_cost`, `org->execution_count++`, `org->virtual_cost_total += vcost`, `res.instructions_executed++`, `res.virtual_cost += vcost`, `res.instruction_counts[opcode]++`, `budget--`.
     - **Dispatch opcode**: apply state transition (`advance = 1`, `yield_tick = false`), then update `org->pc = (pc + advance) % genome->length` when `advance > 0 && genome->length > 0`.
     - **Post-instruction energy check** (evaluated BEFORE `yield_tick` break): if `org->energy <= 0`, set `org->energy = 0`, kill with `PAL_DEATH_ENERGY_EXHAUSTED`, and `break`.
     - If `yield_tick`, `break`.
  5. **Post-loop aging**: If `org->alive`: verify `org->age != UINT32_MAX` (`PAL_ERR_OVERFLOW`), increment `org->age++`; if `org->age >= org->max_lifespan`, kill with `PAL_DEATH_LIFESPAN_REACHED`.

---

## 2. Supported Opcodes & Environment Primitives

All 10 ISA opcodes (`0..9`) execute identically to Python:

| Opcode | Code | Operands | E-Cost | Ref V-Cost | Exact Behavior Implemented in C |
|---|---:|---|---:|---:|---|
| `NOOP` | `0` | `0` | `1` | `1` | Consumes decode slot, advances `(pc + 1) % L` |
| `SENSE` | `1` | `0..3` | `1` | `2` | `0`: local `cell.resources`; `1`: local `cell.occupant_count`; `2`: `pal_env_best_neighbor_direction` (`0..3` for strict `>` neighbor in N/E/S/W priority, `4` otherwise); `3`: post-decode `org->energy` |
| `MOVE` | `2` | `0..4` | `2` | `3` | `dir = (op == 4) ? (r_sense < 4 ? r_sense : -1) : op`; moves via `pal_env_move_occupant` honoring bounds, `toroidal`, self-cell check, and target `cell_capacity` |
| `GATHER` | `3` | `0..16` | `1` | `2` | `want = (op == 0) ? max_gather_per_op : op`; caps by `cargo_room = max(0, max_cargo - stored_resources)`; harvests via overflow-checked `pal_env_harvest` |
| `METABOLIZE` | `4` | `0..16` | `1` | `2` | Converts `min(stored_resources, op == 0 ? stored_resources : op)` units; computes `units * energy_per_resource` in `int64_t` and clamps `org->energy` at `org->max_energy` |
| `REPRODUCE` | `5` | `0..1` | `1` | `5` | Delegates to optional `hooks->repro_fn`; when `NULL`, executes full VM decode/energy/vcost/PC-advance semantics and increments `res.repro_hook_skipped_calls` |
| `MUTATE` | `6` | `0..2` | `2` | `4` | Calls `pal_mutate_self(...)` under `PAL_PRNG_PCG32_V1`, enforces optional `growth_check_fn`, commits genome copy, updates `org->mutation_count` |
| `SKIP_IF` | `7` | `0..3` | `1` | `1` | `0`: `r_sense == 0`; `1`: `r_sense > 0`; `2`: `stored_resources == 0`; `3`: `energy >= cfg->reproduction_energy_threshold`; sets `advance = 2` if true |
| `WAIT` | `8` | `0..4` | `0` | `1` | Advances `(pc + 1) % L` and sets `yield_tick = true` |
| `HALT` | `9` | `0..1` | `0` | `1` | `0`: sets `pc = 0`, `advance = 0`, yields tick; `1`: sets `permanently_halted = 1`, `advance = 0`, yields tick |

---

## 3. Execution-Cost Profiles, Budget Behavior, & Mutation Integration

### 3.1 Execution-Cost Profiles & Observability
`pal_exec_cost_profile_t` decouples simulated virtual instruction cost (`vcost`) from organism metabolic energy (`spec->energy_cost`) while maintaining M1.2.2 telemetry parity:

- **`pal_exec_cost_profile_reference`** (Control A): Sets `op_virtual_costs[op]` from `pal_isa_get_spec(op)->virtual_cost` (`[1, 2, 3, 2, 2, 5, 4, 1, 1, 1]`), `has_virtual_budget = 0`, `virtual_budget_per_tick = 0`.
- **`pal_exec_cost_profile_asymmetric`** (Condition C / D): Sets experimental asymmetric weights `[1, 4, 7, 3, 3, 10, 8, 2, 1, 1]` and configurable `virtual_budget_per_tick` (e.g., `18`).
- **`pal_exec_cost_profile_uniform_capped`** (Condition E control): Sets uniform cost (e.g., `4`) across all 10 opcodes with `virtual_budget_per_tick` (e.g., `18`).
- **Observability separation (`pal_exec_result_t`)**: Distinctly tracks `instructions_attempted`, `instructions_executed`, `instructions_blocked_by_budget` + per-opcode `throttled_instruction_counts[10]`, and `instructions_rejected_by_energy` + per-opcode `energy_rejected_instruction_counts[10]`. Throttled instructions neither advance `pc` nor deduct `spec->energy_cost`, and `res.virtual_cost` resets to `0` at the start of every `pal_interp_execute_tick` call.

### 3.2 `MUTATE` Integration
- `PAL_OP_MUTATE` delegates to `pal_mutate_self(...)` using the caller's `pal_prng_t`, current `org->pc`, `tick`, and `cfg->min_genome_length`/`cfg->max_genome_length`, wiring optional `hooks->mutation_events` and `hooks->mutation_cb`.
- If `new_genome.length > genome->length` and `hooks->growth_check_fn != NULL` returns `false`, `hooks->on_mem_fail_fn` is notified and the organism's existing genome and `mutation_count` remain unmodified. Otherwise `pal_genome_copy` commits `new_genome` and `pal_mutate_apply_counters(org, mres.events_emitted, false)` increments `org->mutation_count`.

---

## 4. Reproduction-Hook Limitation (Intentional M2.1.2 Boundary)

- Full asexual reproduction (`attempt_reproduction`, lineage child allocation, child ID assignment, and memory-accountant reservation) is **not** implemented in M2.1.2.
- `pal_interp_hooks_t` provides the `pal_interp_repro_fn repro_fn` hook interface (`(parent, env, rng, tick, prefer_adjacent, user_ctx)`). When `hooks == NULL` or `hooks->repro_fn == NULL`, `PAL_OP_REPRODUCE` performs exact VM decode, `energy -= 1`, `vcost` accounting, `execution_count++`, `(pc + 1) % L`, and post-instruction energy checks while incrementing `res.repro_hook_skipped_calls`.
- In conformance fixtures containing `REPRODUCE(0)` (`F05_combined_mutate_repro_2t`, `F15_forager_4ticks`), Python uses `min_reproduction_age=99` (matching [run_interpreter_conformance_emu.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/run_interpreter_conformance_emu.py#L84-L94)) so Python's reproduction gate rejects child creation before touching RNG or lineage, isolating single-organism interpreter parity. Full reproduction (`reproduction_attempts`, failure-reason counters, offspring creation) belongs to M2.1.3.

---

## 5. Python-to-C Conformance Methodology & Results

### 5.1 Methodology
[test_interp.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/tests/test_interp.c) runs inside `BaochipRig` (Unicorn RV32) and writes a structured binary snapshot table `g_pal_interp_report` (`magic = 0x50414C34`, `36` unit assertions, plus `16` packed `pal_interp_snap_t` records of `312 B` each). [run_interpreter_conformance_emu.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/run_interpreter_conformance_emu.py) executes the matching scenarios through Python's `Interpreter` (`PAL_PRNG_PCG32_V1`), reads raw Unicorn RAM at `g_pal_interp_report`, and asserts **exact equality** on:
- `energy`, `stored_resources`, `r_sense`, `(grid_x, grid_y)`, `pc`, `age`, `alive`, `permanently_halted`, `death_tick`, `death_cause`, `execution_count`, `virtual_cost_total`, `mutation_count`, full genome `(opcode, operand)` pairs
- `res.virtual_cost`, `instructions_attempted`, `instructions_executed`, `instructions_blocked_by_budget`, `instructions_rejected_by_energy`, `throttled_by_execution_budget`, and all 3 per-opcode 10-element arrays (`instruction_counts`, `throttled_instruction_counts`, `energy_rejected_instruction_counts`)
- Full 4x4 cell resource array, `env.total_resources()`, `env.total_resources_consumed`, and post-tick PCG32 `(state, inc)`

### 5.2 All 16 Bit-Exact Conformance Fixtures
- `F00_noop_budget_wrap`: `NOOP(0)` budget=5 wrap (`e=94, pc=1, exe=5, vc=5, rng=0x92775D483AF913CD`)
- `F01_sense_move_gather_metab`: `SENSE`/`MOVE`/`GATHER`/`METABOLIZE`/`HALT(0)` (`e=26, cargo=1, pos=(2,1), pc=0, exe=5, vc=10`)
- `F02_sense_skip_wait`: `SENSE`/`SKIP_IF(0..2)`/`WAIT` (`e=29, pos=(1,1), pc=0, exe=6, vc=9`)
- `F03_toroidal_move_wrap`: Toroidal N/W boundary wrap (`e=13, pos=(0,3), pc=0, exe=4, vc=10`)
- `F04_cargo_and_energy_caps`: Harvest cargo clamp (`12`) + `METABOLIZE` `max_energy` clamp (`20`) (`e=20, cargo=0, exe=4, vc=7`)
- `F05_combined_mutate_repro_2t`: 2-tick `MUTATE(1)` + `REPRODUCE(0)` hook parity (`e=24, exe=6, vc=13, rng=0xE41BF482652EFFFA`)
- `F06_perm_halt_2ticks`: `HALT(1)` permanent halt over 2 ticks; second tick executes `0` insns and pays basal only (`e=7, exe=0, alive=1`)
- `F07_pc_oob_wrap_skip`: Out-of-bounds initial `pc=5` wrapping on len=2 genome + `SKIP_IF` (`e=17, pc=1, exe=3, vc=3`)
- `F08_basal_starvation`: Basal upkeep starvation (`energy <= basal`) kills before loop (`e=0, exe=0, alive=0`)
- `F09_decode_energy_reject`: Decode energy exhaustion kills organism (`e=0, pc=1, exe=1, alive=0`)
- `F10_post_op_zero_energy`: `MOVE` draining energy to exact `0` triggers post-op energy death (`e=0, pos=(2,1), exe=1, vc=3, alive=0`)
- `F11_asym_budget_throttle`: `pal_exec_cost_profile_asymmetric` (`budget=18`) throttling mid-tick (`e=17, cargo=1, pc=2, exe=2, vc=4`)
- `F12_uniform_capped_throttle`: `pal_exec_cost_profile_uniform_capped` (`cost=4, budget=18`) Control E behavior (`e=28, pc=4, exe=4, vc=16`)
- `F13_zero_energy_wait`: `WAIT(0)` when post-basal `energy == 0` kills before yield break preserves energy exhaustion death (`e=0, pc=1, exe=1, alive=0`)
- `F14_lifespan_death_3t`: 3-tick lifespan aging termination (`e=47, exe=1, vc=1, alive=0`)
- `F15_forager_4ticks`: Multi-tick `default_forager_genome()` foraging crossing `SKIP_IF(3)` threshold (`e=58, pos=(2,2), pc=0, exe=7, vc=16`)

---

## 6. RV32 Builds, ELF Sizes, Stack Frames, & BaochipRig Limitations

### 6.1 Compiled Sizes (`xPack GCC 15.2.0`, `-march=rv32imac_zicsr_zifencei -mabi=ilp32 -std=c99 -Os`)
*(Note: [link_emu.ld](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/platform/rv32_emu/link_emu.ld) places `.rodata`/`.srodata` inside `.text` in linked ELFs.)*

| Artifact | `.text` (B) | `.data` (B) | `.bss` (B) | Total `dec` (B) |
|---|---:|---:|---:|---:|
| `pal_interp.o` | `2300` | `0` | `0` | `2300` |
| `pal_env.o` | `2038` | `0` | `0` | `2038` |
| `test_foundation.elf` | `9304` | `0` | `728` | `10032` |
| `test_runtime_state.elf` | `12620` | `0` | `244920` | `257540` |
| `test_mutate.elf` | `11208` | `0` | `19640` | `30848` |
| `test_interp.elf` | `15812` | `0` | `19440` | `35252` |

- Interpreter struct sizes (RV32 / ILP32): `sizeof(pal_exec_cost_profile_t) = 48 B`, `sizeof(pal_interp_config_t) = 16 B`, `sizeof(pal_exec_result_t) = 148 B`.

### 6.2 Compiler Stack-Frame Usage (`-fstack-usage`)
- `pal_interp_execute_tick`: **`432 B` static**; `pal_exec_cost_profile_reference`: `16 B` static; remaining `pal_interp` config/validation helpers: `0 B` static.
- `pal_env` helpers (`pal_env_init`, `pal_env_move_occupant`, `pal_env_best_neighbor_direction`, `pal_env_collect_open_cells`, `pal_env_harvest`, etc.): **`0–64 B` static**.
- Peak call chain (`pal_interp_execute_tick` -> `pal_mutate_self` (`320 B`) -> `do_substitute` (`80 B`) -> `pal_mutate_random_instruction` (`32 B`)): **`864 B` static** (`< 6%` of the `16 KiB` RV32 stack).

### 6.3 BaochipRig Emulator & Silicon Verification Boundary
- All 4 RV32 ELFs execute cleanly inside Unicorn RV32 (`BaochipRig`) with **`0` emulator violations**:
  - `test_foundation.elf`: `160,140` insns, **`140/140` C unit checks**, PCG32 cross-language vectors **100% BIT-EXACT**
  - `test_runtime_state.elf`: `16,668,958` insns, **`35/35` C unit checks**, **`4/4` init fixtures + `E1/E2` MATCH**
  - `test_mutate.elf`: `160,989` insns, **`29/29` C unit checks**, **`16/16` mutation fixtures MATCH**
  - `test_interp.elf`: `429,918` insns, **`36/36` C unit checks**, **`16/16` interpreter fixtures MATCH**
- **Not verified on physical silicon**: Emulator instruction counts are Unicorn instruction counts, **not** physical Baochip-1x / Dabao clock cycles. Physical board execution (`COM6`), hardware TRNG, BIO co-processor engines, USB CDC runtime I/O, and ReRAM persistence remain **untested** on silicon (physical board untouched).

---

## 7. Exact Reproduction Commands & Verified Regression Summary

1. **Clean RV32 Build**:
   ```powershell
   & "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\build_rv32.ps1" -Clean
   ```
   -> Exit `0`, zero warnings (`-Wall -Wextra -Werror -pedantic`).
2. **RV32 Foundation Conformance (`run_tests_emu.py`)**:
   ```powershell
   C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_tests_emu.py"
   ```
   -> Exit `0`, **`140/140` PASSED**, `0` violations, PCG32 BIT-EXACT.
3. **RV32 Runtime State Conformance (`run_state_conformance_emu.py`)**:
   ```powershell
   C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_state_conformance_emu.py"
   ```
   -> Exit `0`, **`35/35` C checks + `4/4` init fixtures PASSED**, `0` violations.
4. **RV32 Mutation Conformance (`run_mutation_conformance_emu.py`)**:
   ```powershell
   C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_mutation_conformance_emu.py"
   ```
   -> Exit `0`, **`29/29` C checks + `16/16` mutation fixtures PASSED**, `0` violations.
5. **RV32 Interpreter Conformance (`run_interpreter_conformance_emu.py`)**:
   ```powershell
   C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_interpreter_conformance_emu.py"
   ```
   -> Exit `0`, **`36/36` C checks + `16/16` interpreter fixtures PASSED**, `0` violations.
6. **Full Python Test Suite**:
   ```powershell
   python -m pytest -c "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\pyproject.toml" "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\tests" -v
   ```
   -> Exit `0`, **`57/57` PASSED**.
7. **Historical `MT19937` & `PAL_PRNG_PCG32_V1` Baselines**:
   ```powershell
   python "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\experiments\run_baseline.py"
   python "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\experiments\run_pcg32_baseline.py"
   ```
   -> Both exit `0`; `MT19937` (`final_pop=64, births=200, deaths=152, mutations=277, max_gen=6, shannon=2.603, vcost=103033`) and `PAL_PRNG_PCG32_V1` (`final_pop=62, births=181, deaths=135, mutations=186, max_gen=6, shannon=3.2537, vcost=101232`) match accepted reference reports identically (only host wall-clock timing varies).
