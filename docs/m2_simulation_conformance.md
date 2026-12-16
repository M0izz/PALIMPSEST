# PALIMPSEST — M2.1.3 C Reproduction Engine & Full Simulation Conformance

> **Scope Boundary:** This document specifies and verifies **complete C99 asexual reproduction and multi-tick ecosystem simulation conformance** ([pal_repro.h](../c_runtime/include/palimpsest/pal_repro.h)/.c, [pal_metrics.h](../c_runtime/include/palimpsest/pal_metrics.h)/.c, [pal_metrics_summary.h](../c_runtime/include/palimpsest/pal_metrics_summary.h)/.c, and [pal_simulation.h](../c_runtime/include/palimpsest/pal_simulation.h)/.c) against [reproduction.py](../src/palimpsest/reproduction.py) and [simulation.py](../src/palimpsest/simulation.py) under `PAL_PRNG_PCG32_V1`. Physical Dabao silicon (`COM6`, TRNG, BIO, USB runtime I/O, ReRAM persistence) remains untested and out of scope.

---

## 1. Architecture & Implementation Summary

1. **Asexual Reproduction Engine ([pal_repro.h](../c_runtime/include/palimpsest/pal_repro.h), [pal_repro.c](../c_runtime/src/pal_repro.c))**:
   - Implements the Prepare/Commit transaction specified in [m2_reproduction_simulation_architecture.md](m2_reproduction_simulation_architecture.md).
   - Evaluates eligibility gates `0..6` in exact Python order (`dead`, `already_reproduced`, `low_energy`, `low_age`, `max_population`, `cell_full`, `memory_budget`), runs `pal_mutate_genome(source=inherited)` **after** `pal_env_find_reproduction_cell` and **before** `memory_check_fn`, and preserves `rng` advancement on `memory_budget` rejections without burning `next_organism_id` or emitting false mutation events.
   - Pre-validates fixed C storage capacities (`org_arena`, `genome_arena`, `lineage.count + pending_lineage_births < PAL_MAX_LINEAGE_NODES`, target cell capacity, `next_organism_id < INT32_MAX`) in Prepare Step 7 **after** mutation/modeled checks and **before** any irreversible Commit update.
2. **Full Tick Orchestration ([pal_simulation.h](../c_runtime/include/palimpsest/pal_simulation.h), [pal_simulation.c](../c_runtime/src/pal_simulation.c))**:
   - `pal_sim_step` executes: row-major `pal_env_replenish` (`0` PRNG draws) -> reverse Fisher-Yates `pal_prng_shuffle_u16` -> sequential turn loop calling `pal_interp_execute_tick` with live `repro_fn`, `growth_check_fn`, `on_mem_fail_fn`, and `on_mem_allocated_fn` hooks -> immediate post-turn child commit into `new_children_slots[]` & `pal_lineage_record_organism` -> immediate `pal_env_remove_occupant` & `pal_lineage_record_death` on death -> end-of-tick survivor compaction, slot reclamation (`org_arena`/`genome_arena`), newborn activation for `tick + 1`, extinction detection, and integer `pal_tick_metrics_t` snapshot.
   - `pal_sim_run` executes up to `config.ticks` steps respecting `stop_on_extinction` and halting cleanly on `PAL_ERR_CAPACITY` when `PAL_MAX_LINEAGE_NODES` (`2048`) is reached.
3. **Pure-Integer Tick Telemetry & Separate Summary Layer ([pal_metrics.h](../c_runtime/include/palimpsest/pal_metrics.h)/.c, [pal_metrics_summary.h](../c_runtime/include/palimpsest/pal_metrics_summary.h)/.c)**:
   - `pal_sim_step` and `pal_sim_run` contain **zero floating-point operations** and **zero `-lm` / `libc` (`__errno`) dependencies**.
   - `pal_metrics_summarize_tick` and `pal_metrics_summarize_run` compute Shannon diversity (using freestanding IEEE-754 `pal_freestanding_log2`), means, exact half-integer medians (`median_energy_x2 / 2.0`), diversity ratio, utilization ratios, and per-generation cohort deceased lifespans outside the tick loop.

---

## 2. Verification & Cross-Language Parity Results (RV32 `BaochipRig`)

### 2.1 Standalone Reproduction Suite (`test_repro.elf` / [run_repro_conformance_emu.py](../c_runtime/run_repro_conformance_emu.py))
- **`21/21` C unit tests PASSED** (`2,271,498` RV32 instructions, `0` violations).
- **`10/10` Python/C reproduction conformance fixtures `[MATCH]`** (`R00`–`R09`: same-cell, `prefer_adjacent=1`, toroidal wrap, all 7 failure gates, `memory_budget` rejection preserving inherited-mutation PRNG draws without ID burn, structural capacity exhaustion with zero Commit side effects).

### 2.2 Full Multi-Tick & Condition A–E Suite (`test_sim.elf` / [run_sim_conformance_emu.py](../c_runtime/run_sim_conformance_emu.py))
- **`29/29` C unit & lifecycle tests PASSED** (`251,733,705` RV32 instructions, `0` violations), covering: newborn deferral, transient intra-tick memory peak before same-tick parent death, immediate dead-cell spatial removal + end-of-tick compaction, slot reuse across `>128` cumulative births, `PAL_ERR_CAPACITY` lineage exhaustion clean stop, and separated summary calculations.
- **`8/8` multi-tick Python/C differential scenarios `[MATCH]`** (comparing every tick's integer metrics, `mean_energy`, `median_energy`, `mean_genome_length`, `unique_genomes`, opcode/throttle/rejected/repro-fail histograms, modeled memory + transient peaks, final cell resources, all final living organisms, Shannon diversity `<= 1e-9`, and 128-bit PCG32 `(state, inc)`):

| Scenario | Ticks | Final Pop | Births | Deaths | Mutations | Virtual Cost | Shannon (bits) | Final `rng.state` |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| `S0_repro_death_20t` (`seed=999`) | `20` | `3` | `14` | `15` | `124` | `2059` | `1.5850` | `0x9BB63D386BE8E865` |
| `S1_extinction_scarcity` (`seed=31415`) | `6` | `0` | `0` | `6` | `0` | `255` | `0.0000` | `0x286CCBE0BB7AD4AF` |
| `S2_condA_ref_120t` (`seed=20261215`) | `120` | `62` | `181` | `135` | `186` | `101232` | `3.2537` | `0x2C5899F4E11949C3` |
| `S3_condB_mem8192_120t` (`seed=20261215`) | `120` | `42` | `135` | `109` | `197` | `87062` | `3.3389` | `0x97E35E85666222C5` |
| `S4_condC_asym18_120t` (`seed=20261215`) | `120` | `63` | `181` | `134` | `289` | `88091` | `4.3775` | `0xD3B8614F66544318` |
| `S5_condD_comb_120t` (`seed=20261215`) | `120` | `44` | `125` | `97` | `130` | `80225` | `3.4994` | `0x995E671D84D3A77F` |
| `S6_condE_unif4_18_120t` (`seed=20261215`) | `120` | `64` | `144` | `96` | `224` | `92628` | `4.1746` | `0x18EB43B4925EE25D` |
| `S7_seed1001_condD_120t` (`seed=1001`) | `120` | `40` | `140` | `116` | `159` | `74499` | `3.3719` | `0x65B93C0047DC5784` |

---

## 3. RV32 ELF Sizes, Static Stack Estimates, & Full Regression Matrix

### 3.1 Compiler Output (`xPack GCC 15.2.0`, `-std=c99 -Os -Wall -Wextra -Werror -pedantic -nostdlib`)
- `pal_repro.o`: `.text = 1512 B`, `.data = 0 B`, `.bss = 0 B`
- `pal_metrics.o`: `.text = 1224 B`, `.data = 0 B`, `.bss = 0 B`
- `pal_metrics_summary.o`: `.text = 1818 B`, `.data = 0 B`, `.bss = 0 B`
- `pal_simulation.o`: `.text = 5720 B`, `.data = 0 B`, `.bss = 0 B`
- `test_repro.elf`: `.text = 16972 B`, `.data = 0 B`, `.bss = 133856 B` (`dec = 150828 B`)
- `test_sim.elf`: `.text = 38032 B`, `.data = 0 B`, `.bss = 529256 B` (`dec = 567288 B`)
- RV32 Struct Sizes: `pal_repro_config_t = 32 B`, `pal_repro_hooks_t = 28 B`, `pal_repro_runtime_t = 36 B`, `pal_repro_result_t = 32 B`, `pal_sim_config_t = 192 B`, `pal_sim_t = 136576 B`, `pal_tick_metrics_t = 712 B`, `pal_run_summary_t = 2368 B`.

### 3.2 Static Stack-Frame Estimates (`-fstack-usage`)
- `pal_sim_run`: `768 B`, `pal_sim_step`: `1152 B`, `pal_metrics_compute_living_aggregates`: `1104 B`, `pal_repro_attempt`: `1344 B`, `sim_hook_repro`: `128 B`, `pal_env_find_reproduction_cell`: `80 B`, `pal_env_replenish`: `64 B`, `pal_metrics_summarize_tick/run`: `144 B`.
- Worst-case static call chain (`pal_sim_run -> pal_sim_step -> pal_interp_execute_tick -> sim_hook_repro -> pal_repro_attempt -> pal_mutate_genome -> do_substitute -> pal_mutate_random_instruction`): **`5,328 B` static** (`< 33%` of `16 KiB` RV32 stack). These are compiler static-frame estimates, not measured physical hardware high-water marks.

### 3.3 Regression Verification Commands & Results
- Clean build: `.\c_runtime\build_rv32.ps1 -Clean` -> exit `0`, `0` warnings
- `run_tests_emu.py`: **`140/140` PASSED**, `160,140` insns, `0` violations
- `run_state_conformance_emu.py`: **`35/35` C checks + `4/4` init fixtures PASSED**, `16,688,290` insns, `0` violations
- `run_mutation_conformance_emu.py`: **`29/29` C checks + `16/16` fixtures PASSED**, `160,989` insns, `0` violations
- `run_interpreter_conformance_emu.py`: **`36/36` C checks + `16/16` fixtures PASSED**, `429,918` insns, `0` violations
- `run_repro_conformance_emu.py`: **`21/21` C checks + `10/10` fixtures PASSED**, `2,271,498` insns, `0` violations
- `run_sim_conformance_emu.py`: **`29/29` C checks + `8/8` multi-tick scenarios PASSED**, `251,733,705` insns, `0` violations
- Python suite (`pytest`): **`57/57` PASSED**
- Python baselines: `run_baseline.py` (`MT19937`: `final_pop=64, births=200, deaths=152, mutations=277, max_gen=6, vcost=103033`) and `run_pcg32_baseline.py` (`PAL_PRNG_PCG32_V1`: `final_pop=62, births=181, deaths=135, mutations=186, max_gen=6, vcost=101232, shannon=3.2537`) unchanged.

---

## 4. Known Limitations

- **Lineage & cohort compile-time bounds:** `PAL_MAX_LINEAGE_NODES = 2048` halts cleanly via `PAL_ERR_CAPACITY` without partial commits on extreme multi-thousand-tick runs; `PAL_MAX_GEN_COHORTS = 64` caps cohort buckets (`cohort_overflowed = 1` beyond gen 63 while scalar totals remain exact).
- **Simulated vs silicon timing:** All RV32 runs executed inside `BaochipRig` (Unicorn RV32); emulator instruction counts are not physical Baochip-1x clock cycles, and `COM6`, TRNG, BIO, USB CDC runtime I/O, and ReRAM persistence remain untested on silicon.
