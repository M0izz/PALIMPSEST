# PALIMPSEST — M2.1.3 Independent Release Audit

- **Repository**: `palimpsest/`
- **Baseline Commit**: `11fe04ae14fbb672e0112f8ff5e0fdd6f352eee2`
- **Target Scope**: Complete M2.1.3 C99 reproduction engine (`pal_repro.h/.c`), full simulation loop (`pal_simulation.h/.c`), deterministic tick metrics and separate statistical summaries (`pal_metrics.h/.c`, `pal_metrics_summary.h/.c`), environment/organism/lineage/PRNG extensions, RV32 emulator suites, and cross-language conformance harnesses.
- **Safety Boundaries Preserved**: Zero commits or pushes made; zero modifications to tracked `dabao-sdk` files; zero access to `COM6` or physical Dabao hardware; zero rewrites of accepted historical baseline reports.

---

## 1. Executive Verdict

**PASS WITH ONE HARDENING FIX APPLIED.**

The M2.1.3 runtime matches the Python reference bit-for-bit across all tested reproduction fixtures (`10/10`) and full multi-tick ecosystem scenarios (`8/8`, Conditions A–E + extinction + multi-seed) under `PAL_PRNG_PCG32_V1`, with zero Unicorn violations and cleanly isolated memory/lineage limits. One partial-commit defect in standalone `pal_repro_attempt` error handling (plus two missing unit-test paths) was identified and resolved cleanly before finalizing regression runs.

---

## 2. Reproduction Transaction Audit (`pal_repro_attempt`)

Audited [`pal_repro.c`](../c_runtime/src/pal_repro.c) ([lines 113–394](../c_runtime/src/pal_repro.c#L113-L394)) and all called helpers (`pal_mutate_genome`, `pal_slot_arena_alloc`/`free`, `pal_genome_copy`, `pal_organism_init_child`, `pal_env_add_occupant`/`remove_occupant`, `pal_lineage_record_organism`).

### 2.1 Confirmed Defect Found & Fixed

- **Defect (Minor/Moderate — Standalone Transaction Rollback Gap)**:
  Prior to the audit fix, `pal_repro_attempt`:
  1. Did not validate standalone lineage preconditions (`duplicate child_id`, missing `parent->organism_id` node, or broken `last_child_id` sibling tail link) during Prepare when `rt->lineage != NULL && rt->defer_lineage_record == 0U`.
  2. Mutated `*rt->next_organism_id`, invoked `hooks->on_mem_allocated_fn`, and deducted `parent->energy` / incremented `parent->reproduction_count` / set `parent->reproduced_this_tick = 1U` **before** calling `pal_env_add_occupant`, `pal_organism_init_child`, and `pal_lineage_record_organism`. If `pal_env_add_occupant`, `pal_organism_init_child`, or `pal_lineage_record_organism` returned an error after Commit began, `*rt->next_organism_id`, `parent`, `on_mem_allocated_fn`, and arena/occupant state were left partially mutated.
  *(Note: `pal_sim_step` itself could not hit this path because `pal_sim_init` registers all founders, `sim_hook_repro` sets `defer_lineage_record = 1U` and commits `pal_lineage_record_organism` after `pal_interp_execute_tick` returns, and `lineage->count < PAL_MAX_LINEAGE_NODES` is pre-checked in Prepare.)*

- **Exact Correction Applied** ([pal_repro.c](../c_runtime/src/pal_repro.c#L284-L386)):
  1. **Prepare Phase pre-validation**: When `rt->lineage != NULL && rt->defer_lineage_record == 0U`, verify `pal_lineage_find_node(rt->lineage, *rt->next_organism_id) == NULL` (`PAL_ERR_INVALID_ARG`), parent node presence (`PAL_ERR_OUT_OF_BOUNDS`), and valid `last_child_id` link (`PAL_ERR_OUT_OF_BOUNDS`).
  2. **Stage child state on stack (`work_child_org`) & rollback on reversible failures**: Build `pal_organism_init_child(&work_child_org, ...)` and call `pal_env_add_occupant` before notifying `hooks->on_mem_allocated_fn`, writing `rt->organisms[org_slot] = work_child_org`, and calling `pal_lineage_record_organism`, with full rollback (`pal_env_remove_occupant`, slot clearing, `pal_slot_arena_free`) on any failure. Preserving `hooks->on_mem_allocated_fn` immediately before marking `rt->organisms[org_slot]` live and inserting into `rt->lineage` keeps callback timing consistent with Python [`reproduction.py`](../src/palimpsest/reproduction.py#L110-L129) and both `test_repro.c` / `pal_simulation.c` callbacks.
  3. **Irreversible Commit Last**: `*rt->next_organism_id = child_id + 1`, `parent->energy -= cost`, `parent->reproduction_count += 1U`, `parent->reproduced_this_tick = 1U`, and `forward_mutation_events` execute only once zero fallible operations remain.

### 2.2 Targeted Tests Added in [`test_repro.c`](../c_runtime/tests/test_repro.c)

1. `lineage_missing_parent_no_commit_side_effects`: Injects an inconsistent standalone `lineage` missing the live parent's node and asserts `PAL_ERR_OUT_OF_BOUNDS` with zero leaks or mutations across `next_oid`, `parent->energy`, `reproduction_count`, `reproduced_this_tick`, `org_arena.used_count`, `genome_arena.used_count`, `env` occupant count, and `peak_mem`.
2. `mutated_birth_forwards_events_and_callback`: Verifies an untouched path where `mutation_rate > 0` on a successful birth forwards all `events_emitted` into both `hooks->mutation_events` and `hooks->mutation_cb`.

### 2.3 Post-Audit Prepare/Commit Guarantee Summary

| Phase / Failure Point | Organism ID | Arenas & Child Slot | Environment | Parent Energy & Flags | Modeled Memory Hook / `allocation_failures` | Failure Counters & PRNG |
| --- | --- | --- | --- | --- | --- | --- |
| Null / invalid arg / overflow before Prepare step 2 | Unchanged | Unchanged | Unchanged | Unchanged | Unchanged | Unchanged |
| Gates 1–5 (`dead`, `already_reproduced`, `low_energy`, `low_age`, `max_pop`) | Unchanged | Unchanged | Unchanged | `reproduction_attempts++`, `reproduction_failures++` | Unchanged | `reason++`, PRNG untouched |
| Gate 6 (`cell_full`) | Unchanged | Unchanged | Unchanged | `attempts++`, `failures++` | Unchanged | `cell_full++`, PRNG untouched |
| Modeled `memory_check_fn` reject | Unchanged | Unchanged | Unchanged | `attempts++`, `failures++` | `on_mem_fail_fn` increments `allocation_failures` | `memory_budget++`, **mutation PRNG draws preserved** |
| Structural Prepare checks (`next_organism_id`, arenas, `can_place`, `lineage`, `structural_check_fn`) | Unchanged | Unchanged | Unchanged | `attempts++` only (no gate fail recorded) | Unchanged | Mutation PRNG draws preserved |
| Commit step 1 (`alloc` x2, `genome_copy`, `init_child`, `add_occupant`, standalone `lineage`) | Unchanged (rolled back) | Rolled back (`free`) | Rolled back (`remove_occupant`) | `energy`/`repro_count`/`reproduced_this_tick` unchanged | `on_mem_allocated_fn` not prematurely committed on pre-notify failure; `pal_lineage` rolled back cleanly | Events not forwarded until Commit step 2 |

---

## 3. Python Semantic Parity Audit

Audited against [`reproduction.py`](../src/palimpsest/reproduction.py#L42-L130) and [`simulation.py`](../src/palimpsest/simulation.py):

| Semantic Area | Python Reference Behavior | C99 Verification | Status |
| --- | --- | --- | --- |
| Eligibility gate order | `attempts++` -> `dead` -> `already_reproduced` -> `low_energy` -> `low_age` -> `max_population` -> `cell_full` -> `mutate_genome` -> `memory_budget` | [`pal_repro.c`](../c_runtime/src/pal_repro.c#L187-L261), verified by `R03`–`R09` | **Exact** |
| `current_pop` during tick | `len(living) + len(new_children)` passed as `current_population` to `attempt_reproduction` | [`sim_hook_repro`](../c_runtime/src/pal_simulation.c#L361) passes `sim->living_count + ctx->new_children_count` | **Exact** |
| Inherited mutation timing & PRNG on `memory_budget` fail | `mutate_genome` runs before `memory_check`; PRNG advances even when child allocation is rejected | [`pal_repro.c`](../c_runtime/src/pal_repro.c#L239-L261), verified by `R09` & `S0`/`S3`/`S5`/`S7` | **Exact** |
| Child identity allocation | `alloc_id()` runs only after `memory_check` succeeds | `*rt->next_organism_id` consumed only in Commit step 2 | **Exact** |
| Parent energy & cap | `parent.energy -= cost`, child energy `min(parent.max_energy, offspring_initial_energy)` | [`pal_repro.c`](../c_runtime/src/pal_repro.c#L316-L318) | **Exact** |
| Newborn deferral | Newborns go into `new_children` and activate at end-of-tick compaction; age `0`, `execution_count == 0` in birth tick | [`pal_sim_step`](../c_runtime/src/pal_simulation.c#L756-L822), verified in `test_sim.c` & S0–S7 | **Exact** |
| Immediate spatial removal on death | Dead organism removed from `env` cell at end of its turn; living list waits until step 5 compaction | [`pal_sim_step`](../c_runtime/src/pal_simulation.c#L789-L818), verified in `death_cleanup_compacts_slots_and_occupants` | **Exact** |
| End-of-tick compaction & arena reuse | Dead organisms removed, `new_children` appended, free `org`/`genome` slots released | [`pal_sim_step`](../c_runtime/src/pal_simulation.c#L802-L822), verified across `>128` births (`slot_reuse_exceeds_128_births_cleanly`) | **Exact** |
| Lineage death recording | `lineage.record_death(org)` sets `alive`, `death_tick`, `death_cause` immediately when organism dies during turn | [`pal_sim_step`](../c_runtime/src/pal_simulation.c#L791) | **Exact** |

### Untested / Assumed Edge Boundaries

1. **Snapshot genome length cap in test harness (`pal_sim_org_snap_t`)**: [`test_sim.c`](../c_runtime/tests/test_sim.c#L78-L80) snapshots up to `16` instructions per living organism; all living organisms at the end of S0–S7 have genome lengths `<= 16`, so `run_sim_conformance_emu.py` verified full final genomes there, though runtime genomes can grow up to `PAL_MAX_GENOME_LEN = 64` (tested via `F10_max_len_blocked` in mutation tests).
2. **Cohorts beyond `PAL_MAX_GEN_COHORTS = 32`**: `max_generation_reached` and lineage depth remain accurate beyond generation `31`, while per-generation summary bins set `sim->cohort_overflowed = 1U`. No S0–S7 run approached generation `32`.
3. **Host/runtime `PAL_PRNG_PCG32_V1` probability quantization**: Floating-point `mutation_rate` is quantized explicitly into Q0.32 thresholds outside the C runtime; direct C config matching uses `pal_prob_thresh_from_ppm`.
4. **Full lineage tree / per-cell occupant array in `test_sim.c` snapshot**: [`run_sim_conformance_emu.py`](../c_runtime/run_sim_conformance_emu.py#L228-L356) verifies `lineage_count`, `max_lineage_depth`, `cell_resources`, and every living organism's `(grid_x, grid_y)`, while intrusive `first_child_id`/`next_sibling_id`/`death_tick` fields are verified by unit tests in `test_runtime_state.c`, `test_repro.c`, and `test_sim.c`.

---

## 4. Memory and Stack Audit (`RV32 / ILP32`)

### 4.1 `.bss` Breakdown: `sizeof(pal_sim_t) = 136,576 B` vs `test_sim.elf` `.bss = 529,256 B`

Verified via `riscv-none-elf-nm.exe --size-sort -S test_sim.elf` and `riscv-none-elf-size.exe -A test_sim.elf`:

| Symbol | Category | Size (Hex) | Size (Bytes) | Share of `.bss` |
| --- | --- | ---: | ---: | ---: |
| `g_sim` (`pal_sim_t`) | **Production simulation state** | `0x00021580` | `136,576` | `25.8%` |
| `g_hist` (`pal_tick_metrics_t[120]`) | Test history capture buffer (`120 * 712 B`) | `0x00014dc0` | `85,440` | `16.1%` |
| `g_pal_sim_report` (`pal_sim_report_t`) | Test UART/MMIO conformance snapshot (8 scenarios x 120 ticks x 64 orgs) | `0x0004b028` | `307,240` | `58.1%` |
| **Total `.bss`** | | **`0x00081368`** | **`529,256`** | **`100.0%`** |

Production static runtime state (`g_sim`) is **`136,576 B`** (`133.4 KiB`), while **`392,680 B`** (`74.2%`) of `test_sim.elf` `.bss` comes solely from conformance report/history storage in [`test_sim.c`](../c_runtime/tests/test_sim.c#L131-L133).

### 4.2 Reachable Static Stack Call Chains (`-Os -fstack-usage`)

Compiled every module with the exact `build_rv32.ps1` flags plus `-fstack-usage` (all frames `static`; **zero recursion**, **zero VLAs/`alloca`**, **zero dynamic allocation**, **zero libc/libm**). Disjoint sibling branches are NOT summed:

1. **Deepest Production Call Path (Path A — `pal_sim_run` via `PAL_OP_REPRODUCE`)**:
   - `pal_sim_run` (`768 B`)
   - -> `pal_sim_step` (`1,152 B`)
   - -> `pal_interp_execute_tick` (`432 B`)
   - -> `sim_hook_repro` callback (`128 B`)
   - -> `pal_repro_attempt` (`1,424 B`)
   - -> `pal_mutate_genome` (`1,392 B`)
   - -> `do_substitute` (`80 B`) -> `pal_mutate_random_instruction` (`32 B`) -> `pal_prng_below` (`32 B`) -> `pal_prng_below_checked` (`32 B`)
   - **Maximum Reachable Production Stack**: **`5,472 B`** (`5.34 KiB`) from `pal_sim_run`, or **`4,704 B`** (`4.59 KiB`) when stepping directly with `pal_sim_step`.
   - Callback sub-chains inside `pal_repro_attempt`: `sim_hook_mem_check` (`48`) + `pal_mem_accountant_can_allocate_child` (`64`) = `112 B`, and `sim_hook_on_mem_allocated` (`64`) + `sim_alive_and_new_sums` (`16`) = `80 B`; both are sibling branches inside `pal_repro_attempt`, strictly dominated by `pal_mutate_genome` (`1,392 + 176 = 1,568 B`).
2. **Alternative Disjoint Sibling Chains**:
   - **Path B (`PAL_OP_MUTATE`)**: `pal_sim_run` (`768`) + `pal_sim_step` (`1,152`) + `pal_interp_execute_tick` (`432`) + `pal_mutate_self` (`320`) + `do_substitute` (`80`) + `pal_mutate_random_instruction` (`32`) + `pal_prng_below` (`32`) + `pal_prng_below_checked` (`32`) = **`2,848 B`**. (`sim_hook_growth_check` `32` + `pal_mem_accountant_can_grow_genome` `64` = `96 B` runs after `pal_mutate_self` returns.)
   - **Path C (End-of-tick metrics)**: `pal_sim_run` (`768`) + `pal_sim_step` (`1,152`) + `pal_metrics_compute_living_aggregates` (`1,104`) = **`3,024 B`**.
   - **Path D (Separate float summary helpers)**: `pal_metrics_summarize_run` = **`144 B`**; `pal_metrics_summarize_tick` = **`144 B`**.
3. **Worst-Case `test_sim.elf` Test Stack**:
   - `main` (`16 B`) + `run_unit_tests` (`4,144 B`) + Path A (`5,472 B`) = **`9,632 B`** (`9.41 KiB`), vs `run_differential_scenarios`: `16 + 3,008 + 5,472 =` **`8,496 B`**.

### 4.3 SRAM Headroom Verdict

In [`link_emu.ld`](../c_runtime/platform/rv32_emu/link_emu.ld#L5-L10), `SRAM` is `2 MiB` (`0x200000 B`), `.data = 0 B`, and `_stack_size = 0x4000` (`16,384 B`).
- **Production footprint (`pal_sim_t` + max static call path)**: `136,576 + 5,472 = 142,048 B` (`138.7 KiB`, `6.77%` of `2 MiB` SRAM), leaving **> 1.86 MiB** margin before stack/global collision and keeping peak static compiler stack at `58.8%` (`9,632 / 16,384 B`) even inside the heavy `test_sim.elf` harness.
- *Disclaimer*: `-fstack-usage` figures are compiler static frame estimates under `-Os` (excluding any external interrupt/trap handlers not active in `BaochipRig`), not hardware high-water watermark measurements.

---

## 5. Differential Conformance Audit

Audited [`run_repro_conformance_emu.py`](../c_runtime/run_repro_conformance_emu.py) and [`run_sim_conformance_emu.py`](../c_runtime/run_sim_conformance_emu.py):

- **All 8 Multi-Tick Scenarios Passed Bit-Exactly Under `PAL_PRNG_PCG32_V1`**:
  - `S0_repro_death_20t`: `20` ticks, tight `1600 B` memory budget, `prefer_adjacent=1` (`pop=3, births=14, deaths=15, muts=124, vcost=2059, rng=0x9BB63D386BE8E865`).
  - `S1_extinction_scarcity`: early extinction at tick `6` (`ticks_executed=6, extinct_at_tick=6` or last tick, `pop=0, births=0, deaths=6, muts=0, vcost=255, shannon=0.0000, rng=0x286CCBE0BB7AD4AF`).
  - `S2_condA_ref_120t`: Condition A reference (`pop=62, births=181, deaths=135, muts=186, vcost=101232, shannon=3.2537, rng=0x2C5899F4E11949C3`).
  - `S3_condB_mem8192_120t`: Condition B (`8,192 B`) (`pop=42, births=135, deaths=109, muts=197, vcost=87062, shannon=3.3389, rng=0x97E35E85666222C5`).
  - `S4_condC_asym18_120t`: Condition C (`asymmetric`, budget `18/tick`) (`pop=63, births=181, deaths=134, muts=289, vcost=88091, shannon=4.3775, rng=0xD3B8614F66544318`).
  - `S5_condD_comb_120t`: Condition D combined (`pop=44, births=125, deaths=97, muts=130, vcost=80225, shannon=3.4994, rng=0x995E671D84D3A77F`).
  - `S6_condE_unif4_18_120t`: Condition E (`uniform 4`, budget `18/tick`) (`pop=64, births=144, deaths=96, muts=224, vcost=92628, shannon=4.1746, rng=0x18EB43B4925EE25D`).
  - `S7_seed1001_condD_120t`: Seed `1001`, Condition D (`pop=40, births=140, deaths=116, muts=159, vcost=74499, shannon=3.3719, rng=0x65B93C0047DC5784`).
- **Floating-Point Tolerance Usage Verified**:
  - `<= 1e-9` (`shannon`, `mean_energy`, `mean_genome_length`) and `<= 1e-12` (`median_energy_x2 / 2.0`) appear **only** on derived statistical summaries ([lines 262, 310–312](../c_runtime/run_sim_conformance_emu.py#L262-L312)).
  - Every deterministic field (RNG `(state, inc)`, per-tick population, births, deaths by energy/lifespan, energy sum, median x2, genome-length sum, unique genomes, max lineage depth, resources consumed/replenished, total env resources, final cell resources, memory bytes, transient peak memory, memory fail count, throttles, attempted/executed/blocked/rejected instructions per opcode, reproduction attempts/successes/fail reasons, and every living organism's ID, parent ID, energy, cargo, register, age, execution count, virtual cost, generation, repro/mutation stats, position, PC, and genome) uses exact equality (`==`).
- **Extinction & Lineage-Capacity Termination**:
  - `S1_extinction_scarcity` cleanly exercises `stop_on_extinction` early halt and zero-population telemetry.
  - `lineage_exhaustion_halts_cleanly_no_orphans` + `subsequent_step_rejected_after_exhaust` in [`test_sim.c`](../c_runtime/tests/test_sim.c#L476-L506) verify mid-tick `PAL_ERR_CAPACITY` stop without orphan admission and persistent latch rejection on subsequent `pal_sim_step`.

---

## 6. Clean Build & Regression Verification (Post-Fix)

All checks below ran cleanly after the final edits to `pal_repro.c` and `test_repro.c`:

| Verification Step | Command Summary | Result | Emulator Violations / Notes |
| --- | --- | --- | --- |
| Clean RV32 build (`xPack GCC 15.2.0`) | `build_rv32.ps1 -Clean` | **0 warnings, 0 errors** | `test_sim.elf`: `38,104 B .text`, `0 B .data`, `529,256 B .bss` |
| Foundation RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_tests_emu.py` | **140/140 C PASS**, PCG32 vectors exact | `160,140` insns, `0` violations |
| State & Init RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_state_conformance_emu.py` | **35/35 C PASS**, `4/4` init fixtures match | `16,688,290` insns, `0` violations |
| Mutation RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_mutation_conformance_emu.py` | **29/29 C PASS**, `16/16` fixtures match | `160,989` insns, `0` violations |
| Interpreter RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_interpreter_conformance_emu.py` | **36/36 C PASS**, `16/16` fixtures match | `429,918` insns, `0` violations |
| Reproduction RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_repro_conformance_emu.py` | **23/23 C PASS**, `10/10` fixtures match | `2,611,530` insns, `0` violations |
| Full Simulation RV32 suite | `.venv-emu\Scripts\python.exe c_runtime\run_sim_conformance_emu.py` | **29/29 C PASS**, `8/8` scenarios match | `252,358,627` insns, `0` violations |
| Python unit & regression suite | `python -m pytest tests -q` | **57/57 PASS** (`9.85s`) | `0` failed, `0` skipped |
| MT19937 historical baseline | `python experiments\run_baseline.py` | **MATCH** (`pop=64, births=200, deaths=152, muts=277, max_gen=6, vcost=103033`) | Preserved `baseline_report.md` via `git checkout` |
| PCG32 baseline | `python experiments\run_pcg32_baseline.py` | **MATCH** (`pop=62, births=181, deaths=135, muts=186, max_gen=6, vcost=101232, shannon=3.2537`) | Preserved `pcg32_baseline_report.md` via `git checkout` |

### Repository & Hardware Hygiene

- Sibling `dabao-sdk` has **zero modified tracked files** (only the untracked `xpack-riscv-none-elf-gcc-15.2.0-1/` toolchain folder installed during environment setup).
- `palimpsest` working tree contains no `.o`/`.elf`/toolchain binaries (`c_runtime/build/` is gitignored), no commits/pushes were made, and `COM6` / physical Dabao silicon remained untouched.
