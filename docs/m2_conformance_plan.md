# PALIMPSEST — M2.0.0 Cross-Language Conformance Plan

## 1. Purpose

Verify bit-for-bit behavioral parity between the Python reference engine (configured with `PAL_PRNG_PCG32_V1`) and the C99 runtime across all 5 experimental regimes (A–E) and edge-case micro-programs, while keeping JSON I/O completely outside the core C library.

---

## 2. Differential Test Harness Architecture

```text
  [Scenario JSON Fixtures]
    (seed, configs, founders)
       |                |
       v                v
[Python Runner]    [C99 Trace Driver (pal_trace_cli)]
  (pcg32_v1)       (reads fixture / baked config, links libpalimpsest.a,
       |            emits NDJSON trace lines via stdio or RV32 UART)
       v                v
  py_trace.ndjson   c_trace.ndjson
       \                /
        v              v
  [palimpsest/tools/diff_conformance.py]
    -> Exact field-by-field assertions
    -> Float tolerance checks (<= 1e-9)
    -> Per-tick divergence locator (tick, organism_id, field)
```

1. **Runtime Independence**: Core C99 modules (`pal_*.c`) expose read-only structs (`pal_sim_t`, `pal_tick_metrics_t`, `pal_exec_result_t`) and optional event callbacks (`on_mutation_event`). JSON serialization lives **strictly in** `c99/drivers/pal_trace_cli.c`.
2. **Execution Environments**:
   - **RV32 Emulation (Ready Today)**: Compile `pal_trace_cli` using verified `dabao-sdk/xpack-riscv-none-elf-gcc-15.2.0-1/bin/riscv-none-elf-gcc.exe` (`-std=c99 -Wall -Wextra -Werror`) and run under `.venv-emu` (`baochip_emu.py`) capturing UART NDJSON lines.
   - **Host Native x86_64 (Optional Fast Path)**: Compile the exact same sources with host `gcc` / `clang` `-std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined` once a host C toolchain is installed.

---

## 3. Canonical Trace Schema (`palimpsest-trace-v1`)

Newline-delimited JSON (`NDJSON`) with 3 record types:

1. **`header`**:
   - `"schema": "palimpsest-trace-v1"`
   - `"runtime": "python" | "c99-host" | "c99-rv32-emu"`
   - `"prng": "PAL_PRNG_PCG32_V1"`
   - `"seed": <uint64>`
   - `"config"`: normalized integer parameters (`ticks`, `grid_w`, `grid_h`, `budget_bytes`, `op_costs`, `exec_budget`, `mutation_rate_q0_32`).
2. **`tick`** (emitted after every `step()`, optionally with `--trace-level=summary|full`):
   - `tick`, `population`, `births`, `deaths`, `deaths_by_energy`, `deaths_by_lifespan`
   - `total_env_resources`, `resources_consumed_tick`, `resources_replenished_tick`
   - `memory_used_bytes`, `peak_memory_used_bytes_tick`, `memory_allocation_failures_cumulative`
   - `instructions_attempted_tick`, `instructions_executed_tick`, `instructions_blocked_by_budget_tick`, `instructions_rejected_by_energy_tick`
   - `throttled_instruction_counts_tick` (`[c0..c9]`), `instruction_counts` (`[c0..c9]`), `repro_failures_by_reason` (`[r0..r6]`)
   - `total_virtual_execution_cost`, `cumulative_virtual_execution_cost`, `max_lineage_depth`, `unique_genomes`, `shannon_diversity`
   - `organisms` *(when `full`)*: sorted by `organism_id`: `[id, parent_id, generation, x, y, energy, stored_resources, age, pc, r_sense, alive, permanently_halted, execution_count, [[op, operand], ...]]`.
3. **`summary`**:
   - `ticks_executed`, `extinct_at_tick`, `final_population`, `peak_population`, `total_births`, `total_deaths`, `total_mutations`, `cumulative_virtual_execution_cost`, `peak_memory_used_bytes`, `final_memory_used_bytes`, `total_memory_allocation_failures`, `total_execution_budget_throttles`, `total_instructions_attempted`, `total_instructions_executed`, `total_instructions_blocked_by_budget`, `total_instructions_rejected_by_energy`, `max_lineage_depth`, `measured_wall_time_ms` (informational only).

---

## 4. Field Comparison Policy (Exact vs Tolerance vs Excluded)

| Comparison Tier | Fields / Behaviors | Pass Criterion |
| --- | --- | --- |
| **Bit-Exact Match (`==`)** | `organism_id`, `parent_id`, `generation`, `birth_tick`, `death_tick`, `death_cause`, `genome` instruction sequence `(opcode, operand)`, `x`, `y`, `energy`, `stored_resources`, `age`, `pc`, `r_sense`, `alive`, `permanently_halted`, `population`, `births`, `deaths`, `total_mutations`, `max_lineage_depth`, `unique_genomes`, `total_resources_consumed/replenished`, all decode/throttle/rejection counts, `repro_failures_by_reason`, `memory_used_bytes`, `peak_memory_used_bytes`, `memory_allocation_failures`, `extinct_at_tick` | **Zero mismatch** across every tick and organism |
| **IEEE-754 Tolerance (`abs(a-b) <= 1e-9`)** | `shannon_diversity`, `mean_energy`, `mean_genome_length`, `execution_budget_utilization`, `memory_utilization`, `mean_virtual_cost_per_organism` | Accounts for RV32 soft-float `log2()` / division ULP rounding vs host x86_64 CPython |
| **Excluded from Functional Equivalence** | `measured_wall_time_ms`, physical `sizeof` vs modeled memory weights, RV32 cycle counts | Recorded purely as runtime telemetry |

---

## 5. Mandatory Conformance Test Corpus

1. **Opcode & VM Micro-Suite (12 deterministic unit scenarios)**:
   - Single-tick `SENSE(0..3)` + `MOVE(4)` tie-breaking; `GATHER(0/16)` cargo cap; `METABOLIZE` `max_energy` clamp; `SKIP_IF(0..3)` + wrap at `L=1` and `L=3`; `WAIT` yield vs `HALT(0)` PC reset vs `HALT(1)` permanent halt; basal starvation before loop; post-op energy exhaustion; throttled `pc`/energy preservation; rejected energy decode counts.
2. **Reproduction & Memory Micro-Suite (6 scenarios)**:
   - All 7 reproduction failure reasons in priority order; contiguous ID preservation on failed allocation; `on_memory_allocated` intra-tick transient peak before same-tick parent death; shorter vs longer mutated offspring rejection at exact byte boundary; `MUTATE` modes `0..2` including retry-once when `new == old`.
3. **Full Ecology Macro-Suite (All 5 Regimes × Multiple Seeds)**:
   - Conditions **A, B, C, D, E** for seeds `[20261215, 1001, 1002]` (`120` ticks, `--trace-level=full` on tick `0..20` and `--trace-level=summary` on `0..119`).
4. **Failure Triage Rule**: Any first mismatch halts diff and prints `(condition, seed, tick, organism_id, field, python_val, c99_val)` along with the preceding RNG draw count for immediate root-cause isolation.

## 6. Current M2 Conformance Scope

- **Established**:
  - **M2.0.2**: Bit-exact cross-language agreement on `PAL_PRNG_PCG32_V1` seeding, raw `next_u32`, `below` rejection sampling, `range_i32`, `Q0.32` thresholds, and `bernoulli_q32` between Python (`palimpsest.prng.Pcg32Random`) and RV32 C99 (`c_runtime/src/pal_prng.c`).
  - **M2.1.0**: Bit-exact initialization conformance across row-major grid jitter, founder placement, initial organism/genome state, lineage roots, modeled memory bytes, and post-init PRNG state (`pal_sim_init`).
  - **M2.1.1**: Bit-exact mutation primitive conformance across substitution retry-once, operand tweak wrap/fallback, insertion/deletion order, event sequences, RNG draw consumption, and overflow-safe event buffers (`pal_mutate_genome`, `pal_mutate_self`).
  - **M2.1.2**: Bit-exact single-organism VM interpreter conformance (`36/36` RV32 C tests and `16/16` fixtures) across all 10 opcodes (`REPRODUCE` hook stubbed/unattached), basal upkeep, execution-budget throttling, decode energy starvation, PC wrapping/halting, and environment interactions ([m2_interpreter_conformance.md](m2_interpreter_conformance.md)).
  - **M2.1.3**: Bit-exact end-to-end C99 asexual reproduction & full multi-tick ecosystem conformance (`21/21` repro tests + `10/10` fixtures; `29/29` simulation tests + `8/8` multi-tick scenarios including 120-tick `seed=20261215` Conditions A–E and `seed=1001` Condition D in `BaochipRig`) under `PAL_PRNG_PCG32_V1` ([m2_simulation_conformance.md](m2_simulation_conformance.md)).
- **Not Yet Established**: Multi-seed full 30-seed C sweep, physical Dabao silicon execution (`COM6`), and TRNG/BIO/USB/ReRAM integration. Historical `MT19937` benchmarks and `PAL_PRNG_PCG32_V1` baselines remain separately versioned.
