# PALIMPSEST — M2.1.2 C Interpreter Engine & Cross-Language Conformance

> **Scope Boundary:** This document specifies and verifies **single-organism VM interpreter execution conformance** ([pal_interp.h](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/include/palimpsest/pal_interp.h), [pal_interp.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_interp.c), and environment execution helpers in [pal_env.c](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/src/pal_env.c)) against [interpreter.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/interpreter.py) under `PAL_PRNG_PCG32_V1`. Full reproduction gating, population turn scheduling, full multi-organism simulation loop, and physical Dabao hardware behaviors remain out of scope for M2.1.2.

---

## 1. Audited Python Interpreter Lifecycle

Derived directly from [interpreter.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/interpreter.py), [environment.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/environment.py), [instruction_set.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/instruction_set.py), [organism.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/organism.py), and [substrate.py](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest/substrate.py):

1. **Pre-execution checks**:
   - Validate configs (`max_instructions_per_tick` in `[1, PAL_MAX_INSNS_PER_TICK]`, `min_genome_length >= 1`, `max_genome_length <= 64`, `basal_metabolic_cost >= 0`, `reproduction_energy_threshold >= 1`), `pal_exec_cost_profile_t`, `env->config`, `pal_organism_t`, alive flag (`!alive` returns `PAL_OK` immediately with `0` energy/age change), `(grid_x, grid_y)` inside `env`, genome length/instructions, and optional `hooks->mutation_events` buffer validity **before** mutating organism state.
   - Reset `org->reproduced_this_tick = 0`.
2. **Basal metabolic upkeep**:
   - If `basal_metabolic_cost > 0`: if `org->energy <= basal_metabolic_cost`, set `org->energy = 0`, kill organism with `PAL_DEATH_ENERGY_EXHAUSTED` at `tick`, and return immediately (`instructions_attempted == 0`, no age increment). Else `org->energy -= basal_metabolic_cost`.
3. **Bounded instruction loop** (skipped if `org->permanently_halted != 0`):
   - `budget = cfg->max_instructions_per_tick`; while `budget > 0 && org->alive && !org->permanently_halted`:
   - Wrap `if (org->pc >= genome->length) org->pc %= genome->length`.
   - Fetch and validate `genome->code[org->pc]`.
   - Overflow check `res.virtual_cost + vcost`, `org->virtual_cost_total + vcost`, and `org->execution_count + 1` via `pal_u32_add_checked` **before** deducting decode energy.
   - Increment `res.instructions_attempted`.
   - **Virtual execution-budget throttle**: if `exec_profile && exec_profile->has_virtual_budget && (res.virtual_cost + vcost > exec_profile->virtual_budget_per_tick)`, set `res.throttled_by_execution_budget = 1`, increment `res.instructions_blocked_by_budget` and `res.throttled_instruction_counts[opcode]`, and `break` (**no PC advance, no instruction energy deducted**).
   - **Decode energy check**: if `org->energy < spec->energy_cost`, increment `res.instructions_rejected_by_energy` and `res.energy_rejected_instruction_counts[opcode]`, set `org->energy = 0`, kill with `PAL_DEATH_ENERGY_EXHAUSTED`, and `break`.
   - Commit decode: `org->energy -= spec->energy_cost`, `org->execution_count++`, `org->virtual_cost_total += vcost`, `res.instructions_executed++`, `res.virtual_cost += vcost`, `res.instruction_counts[opcode]++`, `budget--`.
   - Dispatch opcode (`advance = 1`, `yield_tick = false`), update `org->pc = (pc + advance) % length` when `advance > 0`.
   - **Post-instruction energy check** (runs BEFORE `yield_tick` break): if `org->energy <= 0`, set `org->energy = 0`, kill with `PAL_DEATH_ENERGY_EXHAUSTED`, and `break`.
   - If `yield_tick`, `break`.
4. **Post-loop aging**:
   - If `org->alive`: checked `org->age == UINT32_MAX` (`PAL_ERR_OVERFLOW`), else increment `org->age++`; if `org->age >= org->max_lifespan`, kill with `PAL_DEATH_LIFESPAN_REACHED`.

---

## 2. Implemented Opcodes & Environment Primitives

All 10 ISA opcodes (`0..9`) execute identically to Python:

| Opcode | Code | Operands | E-Cost | Ref V-Cost | Exact Behavior Implemented in C |
|---|---:|---|---:|---:|---|
| `NOOP` | `0` | `0` | `1` | `1` | Consumes slot, advances `(pc + 1) % L` |
| `SENSE` | `1` | `0..3` | `1` | `2` | `0`: local `cell.resources`; `1`: local `cell.occupant_count`; `2`: `pal_env_best_neighbor_direction` (`0..3` for strict max neighbor, `4` otherwise); `3`: post-decode `org->energy` |
| `MOVE` | `2` | `0..4` | `2` | `3` | `dir = (op == 4) ? (r_sense < 4 ? r_sense : -1) : op`; moves via `pal_env_move_occupant` honoring grid bounds, `toroidal`, and target `cell_capacity` |
| `GATHER` | `3` | `0..16` | `1` | `2` | `want = (op == 0) ? max_gather_per_op : op`; caps by `cargo_room = max_cargo - stored_resources`; harvests via overflow-checked `pal_env_harvest` |
| `METABOLIZE` | `4` | `0..16` | `1` | `2` | Converts `min(stored_resources, op == 0 ? stored_resources : op)` units; multiplies in `int64_t` and clamps `org->energy` at `org->max_energy` |
| `REPRODUCE` | `5` | `0..1` | `1` | `5` | Invokes optional `hooks->repro_fn` if attached; when `NULL`, executes full VM decode/energy/vcost/PC-advance semantics and increments `repro_hook_skipped_calls` |
| `MUTATE` | `6` | `0..2` | `2` | `4` | Calls `pal_mutate_self(...)` with `PAL_PRNG_PCG32_V1`, enforces optional `growth_check_fn`, copies new genome, updates `org->mutation_count` |
| `SKIP_IF` | `7` | `0..3` | `1` | `1` | `0`: `r_sense==0`; `1`: `r_sense>0`; `2`: `stored_resources==0`; `3`: `energy >= cfg->reproduction_energy_threshold`; sets `advance = 2` if true |
| `WAIT` | `8` | `0..4` | `0` | `1` | Advances `(pc + 1) % L` and yields remaining tick (`yield_tick = true`) |
| `HALT` | `9` | `0..1` | `0` | `1` | `0`: sets `pc = 0`, `advance = 0`, yields tick; `1`: sets `permanently_halted = 1`, `advance = 0`, yields tick |

---

## 3. Reproduction-Hook Boundary (Intentional M2.1.2 Limitation)

- Per M2.1.2 scope exclusions, full asexual reproduction (`attempt_reproduction`, lineage child node allocation, child ID/arena allocation) is **not** implemented here.
- `pal_interp_execute_tick` delegates `PAL_OP_REPRODUCE` via `hooks->repro_fn`. With `hooks == NULL` (or `repro_fn == NULL`), `PAL_OP_REPRODUCE` performs exact VM decode, virtual cost accumulation, `energy -= 1`, `execution_count++`, `(pc + 1) % L`, and post-instruction energy checks while incrementing `res.repro_hook_skipped_calls`.
- In conformance fixtures containing `REPRODUCE(0)` (`F05`, `F15`), Python configures `reproduction_energy_threshold` or `min_reproduction_age=99` so Python's `REPRODUCE(0)` naturally does not spawn children or draw RNG during interpreter-only testing, isolating VM parity. Child-creation & `reproduction_attempts` / `reproduction_failures` parity belongs to the upcoming reproduction milestone.

---

## 4. Measured Sizes, Stack Frames, and Verification Results

### 4.1 RV32 Build & Section Sizes (`xPack GCC 15.2.0`, `-march=rv32imac_zicsr_zifencei -mabi=ilp32 -std=c99 -Os`)
*(Note: [link_emu.ld](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/c_runtime/platform/rv32_emu/link_emu.ld) places `.rodata`/`.srodata` inside `.text` in linked ELFs.)*

- `pal_interp.o`: `.text = 2260 B`, `.rodata = 40 B`, `.data = 0 B`, `.bss = 0 B` (`dec = 2300 B`)
- `pal_env.o`: `.text + .rodata = 2038 B`, `.data = 0 B`, `.bss = 0 B`
- `test_interp.elf`: `.text = 15812 B`, `.data = 0 B`, `.bss = 19440 B` (`dec = 35252 B`)
- Struct sizes: `sizeof(pal_exec_cost_profile_t) = 48 B`, `sizeof(pal_interp_config_t) = 16 B`, `sizeof(pal_exec_result_t) = 148 B`.

### 4.2 Compiler Stack-Frame Usage (`-fstack-usage`)
- `pal_interp_execute_tick`: **`432 B` static**; `pal_exec_cost_profile_reference`: `16 B` static; remaining config/validation helpers: `0 B` static.
- `pal_env` functions (`pal_env_init`, `pal_env_move_occupant`, `pal_env_best_neighbor_direction`, etc.): **`0–64 B` static** per function.
- Peak call chain (`pal_interp_execute_tick` -> `pal_mutate_self` -> `do_substitute` -> `pal_mutate_random_instruction`): `~864 B` static against `16 KiB` RV32 stack.

### 4.3 Emulator Limitations
- Executed in Unicorn RV32 (`BaochipRig`), which validates RV32IMAC instruction execution, memory permissions, UART output, and state determinism (`429,918` emulator instructions for `test_interp.elf`, `0` violations). Emulator instruction counts are **not** physical Baochip-1x/Dabao silicon clock cycles, and TRNG, BIO, USB, and ReRAM persistence remain unemulated/untested on silicon.

### 4.4 Exact Commands & Post-Rebuild Pass Summary

1. Clean build: `& "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\build_rv32.ps1" -Clean` -> exit `0`
2. Interpreter conformance: `C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_interpreter_conformance_emu.py"` -> exit `0`, **`36/36` C unit tests PASSED**, **`16/16` cross-language fixtures BIT-EXACT**
3. Foundation conformance: `C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_tests_emu.py"` -> exit `0`, **`140/140` PASSED**
4. Runtime state conformance: `C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_state_conformance_emu.py"` -> exit `0`, **`35/35` C tests + `4/4` fixtures + `E1/E2` PASSED**
5. Mutation conformance: `C:\Users\Moiz\Desktop\PALIMPSEST\.venv-emu\Scripts\python.exe "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\c_runtime\run_mutation_conformance_emu.py"` -> exit `0`, **`29/29` C tests + `16/16` fixtures PASSED**
6. Python tests: `python -m pytest -c "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\pyproject.toml" "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\tests" -v` -> exit `0`, **`57/57` PASSED**
7. Baselines: `run_baseline.py` (`MT19937`) and `run_pcg32_baseline.py` (`PAL_PRNG_PCG32_V1`) -> exit `0`, all reference ecological metrics identical.
