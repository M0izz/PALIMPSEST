# PALIMPSEST — M2.0.0 Portable C99 Runtime Architecture

## 1. Objective & Design Constraints

This specification defines a freestanding, portable **C99 (`-std=c99`)** architecture for PALIMPSEST whose execution semantics match the Milestone 1.2.2 Python reference engine while requiring **zero dynamic heap allocation (`malloc`/`free`)**, **zero recursion**, **zero `eval`/`exec`**, and **zero target-specific peripheral dependencies** inside the core engine.

- **Behavioral baseline**: [src/palimpsest/](file:///C:/Users/Moiz/Desktop/PALIMPSEST/palimpsest/src/palimpsest) (`M1.2.2`).
- **Compiler baseline observed on host**: `riscv-none-elf-gcc.exe (xPack GNU RISC-V Embedded GCC x86_64) 15.2.0` is available inside `dabao-sdk/`; no Windows host `gcc`, `clang`, or `cl` binary is currently in `PATH`. All core code targets strict ISO C99 + `<stdint.h>`, `<stddef.h>`, `<stdbool.h>` so it compiles identically on RV32IMAC (for `.venv-emu` Unicorn validation) and 64-bit host compilers.

---

## 2. Layered Module Architecture

```text
+-------------------------------------------------------------------------+
|                   Optional Driver / Harness Layer                       |
|   c99/drivers/pal_trace_cli.c   (host stdio or emulator UART JSON out)  |
|   c99/drivers/pal_io_json.c     (JSON trace emitter; NOT in core lib)   |
+------------------------------------+------------------------------------+
                                     | uses read-only views & step() API
+------------------------------------v------------------------------------+
|                      Core Runtime Orchestrator                          |
|   pal_simulation.h / .c : Init founders, turn shuffle, tick loop, peaks |
|   pal_metrics.h / .c    : Tick & run telemetry (integers + optional f64)|
+----------+---------------+---------------+----------------+-------------+
           |               |               |                |
+----------v---+   +-------v------+  +-----v--------+  +----v------------+
| pal_interp   |   | pal_repro &  |  | pal_env      |  | pal_lineage &   |
| (Bounded VM) |-->| pal_mutate   |  | (2D Grid,    |  | pal_memory      |
|              |   | (Indels/Sub) |  |  Resources)  |  | (Modeled Budget)|
+------+-------+   +------+-------+  +------+-------+  +-----------------+
       |                  |                 |
+------v------------------v-----------------v-----------------------------+
|                   Foundation & Deterministic Primitives                  |
|   pal_limits.h  pal_types.h  pal_isa.h  pal_prng.h                      |
|   (Compile-time bounds, opcode specs, PCG32_V1 PRNG, uint32 math)       |
+-------------------------------------------------------------------------+
```

---

## 3. Module Boundaries & Responsibilities

Every core module lives under `c99/include/palimpsest/` and `c99/src/` and avoids `<stdio.h>`, `<stdlib.h>` heap functions, and platform HAL headers (`uart.h`, `trng.h`, `rram.h`, `bio.h`):

| Module | Responsibilities | Allowed Dependencies | Forbidden Dependencies |
| --- | --- | --- | --- |
| `pal_limits.h` | Compile-time array bounds (`PAL_MAX_POPULATION`, `PAL_MAX_GENOME_LEN`, `PAL_MAX_GRID_W/H`, `PAL_MAX_LINEAGE_NODES`, etc.) | None | Runtime config |
| `pal_types.h` | Fixed-width integer aliases, `pal_status_t` error enum, `pal_death_cause_t`, `pal_repro_fail_reason_t` | `<stdint.h>`, `<stddef.h>`, `<stdbool.h>` | `<stdio.h>`, `<stdlib.h>` |
| `pal_prng.h / .c` | Versioned `PAL_PRNG_PCG32_V1` state, `SplitMix64` seeding, bounded `u32`, `Q0.32` probability draws, Fisher-Yates shuffle | `pal_types.h` | `rand()`, `time()`, host `random`, `trng.h` |
| `pal_isa.h / .c` | `pal_opcode_t` (`0..9`), `pal_instruction_t`, `pal_insn_spec_t` lookup table, operand/genome validation | `pal_limits.h`, `pal_types.h` | Dynamic strings, function pointers to host |
| `pal_env.h / .c` | Bounded grid cells, cell occupant fixed arrays, resource harvest/replenish, `best_neighbor_direction`, `find_reproduction_cell` | `pal_limits.h`, `pal_types.h`, `pal_prng.h` | Dynamic vectors |
| `pal_memory.h / .c` | Python-equivalent **modeled byte budget** (`MemoryAccountant`), child & genome growth checks, allocation failure counter | `pal_types.h` | `malloc()`, `sizeof()` mixing |
| `pal_lineage.h / .c` | Fixed-capacity append-only genealogy array with intrusive `first_child_id` / `next_sibling_id` indices & depth tracking | `pal_limits.h`, `pal_types.h` | Recursive tree traversal (`ancestors` uses bounded loop) |
| `pal_mutate.h / .c` | Inherited `mutate_genome` (`sub`, `insert`, `delete`) and `apply_self_mutation` (`mode 0..2`) | `pal_isa.h`, `pal_prng.h` | Dynamic buffers |
| `pal_repro.h / .c` | All 7 reproduction gates in exact Python order, slot allocation, memory guard & `on_memory_allocated` hook | `pal_env`, `pal_mutate`, `pal_memory`, `pal_lineage` | Burning IDs on rejected allocations |
| `pal_interp.h / .c` | Bounded per-organism tick VM: basal cost, budget throttle before decode, energy check, 10-opcode dispatch, observability counters | `pal_isa`, `pal_env`, `pal_repro`, `pal_mutate` | Dynamic dispatch/JIT, `setjmp` |
| `pal_metrics.h / .c` | Tick & run summary structs (`attempted/executed/blocked/rejected`, throttled opcodes, Shannon diversity when `<math.h>` enabled) | `pal_isa.h`, `pal_types.h` | JSON formatting inside core |
| `pal_simulation.h / .c` | `pal_sim_t` owning all arenas, `pal_sim_init`, `pal_sim_step`, `pal_sim_run`, transient intra-tick peak memory tracking | Core modules above | Globals / mutable singletons |
| `drivers/pal_trace_cli.c` | Host CLI / RV32 UART conformance driver reading `pal_sim_t` and emitting NDJSON trace lines | Core + `<stdio.h>` or UART putchar | Mutating core rules |

---

## 4. Static Safety & Determinism Rules

1. **Zero Heap Allocation**: All simulation state is held inside caller-allocated or static `pal_sim_t`. Attempting to grow beyond `PAL_MAX_POPULATION`, `PAL_MAX_LINEAGE_NODES`, or grid limits fails cleanly with `PAL_ERR_CAPACITY` (at init) or deterministic rejection counters (during evolution).
2. **Zero Unbounded Loops or Recursion**: Every loop is statically bounded (`<= max_instructions_per_tick`, `<= PAL_MAX_GENOME_LEN`, `<= PAL_MAX_POPULATION`, `<= PAL_MAX_GRID_CELLS`, `<= PAL_MAX_LINEAGE_NODES`). Tree ancestor/depth queries iterate at most `PAL_MAX_LINEAGE_NODES` steps and check `generation < PAL_MAX_LINEAGE_NODES`.
3. **No Global Mutable State**: All RNG state lives inside `sim->rng`; two `pal_sim_t` structs can execute concurrently or sequentially with zero cross-contamination.
4. **Pure Integer Simulation Core**: Survival, energy, coordinates, resource counts, mutation decisions, execution throttling, and modeled memory checks depend **only on integer/fixed-point arithmetic** (`uint32_t`/`int32_t`/`uint64_t`). Floating point (`double`) is confined strictly to post-tick statistical summaries (`mean`, `shannon_diversity` via `log2`, utilization ratios).

---

## 5. Proposed M2 Implementation Sequence

1. **M2.1 — Cross-Language PRNG & Python Reference Hook**: Add `PAL_PRNG_PCG32_V1` adapter (`palimpsest.prng`) behind an opt-in config flag in Python (`rng_backend="pcg32_v1"`), keeping `MT19937` default untouched; test determinism & distribution invariance in `pytest`.
2. **M2.2 — C99 Foundation & VM Core**: Implement `pal_limits.h`, `pal_types.h`, `pal_prng`, `pal_isa`, `pal_env`, `pal_memory`, `pal_lineage`, `pal_mutate`, `pal_repro`, `pal_interp`, `pal_metrics`, `pal_simulation` with `-std=c99 -Wall -Wextra -Werror`.
3. **M2.3 — Host / Emulator Differential Trace Conformance**: Build minimal JSON trace driver (`pal_trace_cli.c`) and differential Python-vs-C verifier across Conditions A–E and edge-case micro-programs (`docs/m2_conformance_plan.md`).
4. **M2.4 — RV32 Emulator Execution Check**: Compile with `riscv-none-elf-gcc 15.2.0` for `dabao-sdk` RV32 memory map and verify execution/SRAM footprint in `.venv-emu` (`baochip_emu.py`) before any physical hardware discussion.

---

## 6. Unresolved Architectural Decisions

1. **Lineage Archive Capacity Sizing (`PAL_MAX_LINEAGE_NODES`)**: In 120-tick M1.2 runs (`seed=20261215`, Condition A), cumulative births reached `216` total organisms; longer 1,000-tick runs would exhaust a small static archive unless configured with higher `PAL_MAX_LINEAGE_NODES` or an explicit `stop_on_lineage_full` vs ring-buffer archival policy (note: ring-buffer eviction would alter modeled `24 B/node` pressure relative to Python unless Python adopts matching policy).
2. **Genome Storage Pool**: Dedicated `PAL_MAX_POPULATION` active genome slots vs `PAL_MAX_LINEAGE_NODES` immutable historical genome archive (recommended: **active living genome pool of `PAL_MAX_POPULATION` slots**, freeing slots on death just as Python's modeled memory frees `64 B + len*4 B`, keeping SRAM compact!).
3. **Host Compiler Availability on Windows**: Currently only `riscv-none-elf-gcc` is installed; decide whether M2.3 runs via RV32 `.venv-emu` only initially or alongside a local Windows x86_64 C99 toolchain (`clang` / `mingw-gcc`).
4. **Mutation History Ring Buffer**: Python accumulates `MutationEvent` objects per organism without bound; decide whether C99 tracks only `mutation_count` + `inherited_mutation_count` in `pal_organism_t` or keeps a bounded fixed ring (`PAL_MAX_MUTATION_LOG_PER_ORG`) for trace comparison.
