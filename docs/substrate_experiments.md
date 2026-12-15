# PALIMPSEST Milestone 1.2 — Substrate-Pressure Experimental Design, Assumptions, and Limitations

## 1. Objective

Milestone 1.2 introduces controlled computational substrate constraints into the pure-Python reference ecology without altering Experiment A (`SOFTWARE_REFERENCE`) or touching physical Dabao hardware.

Five paired experimental conditions are evaluated across identical founder genomes (`default_forager_genome` + `exploratory_mutator_genome`, 16 initial organisms, 120 ticks, `10x10` resource grid, `max_population=64`, `mutation_rate=0.06`) and 30 matched random seeds (`20261215` plus `1001..1029`):

1. **Experiment A (`A_SOFTWARE_REFERENCE`)**: Control group matching Milestone 1.1 (`run_baseline.py`). No modeled byte budget cap and uniform reference virtual instruction costs with no per-tick virtual cost throttle.
2. **Experiment B (`B_MEMORY_CONSTRAINED`)**: Explicit modeled byte budget (`8192 B` total state partition) enforced on founder allocation, offspring creation, and any genome growth.
3. **Experiment C (`C_EXECUTION_CONSTRAINED`)**: Experimental asymmetric virtual execution cost profile (`1..10` units/op, unweighted mean `4.0`) with a hard `18`-unit/tick virtual execution budget per organism. Metabolic energy costs (`InstructionSpec.energy_cost`) stay isolated and unchanged.
4. **Experiment D (`D_COMBINED_PRESSURE`)**: Combines Experiment B's `8192 B` memory cap with Experiment C's `18`-unit/tick asymmetric execution cap. No TRNG, BIO, or RRAM persistence assumptions are introduced.
5. **Experiment E (`E_UNIFORM_CAPPED`, M1.2.2)**: Uniform experimental virtual execution cost (`4` units across every opcode, matching Condition C's `4.0` unweighted mean cost) under the same `18`-unit/tick budget, isolating pure throughput throttling (`E - A`) from asymmetric opcode weighting (`C - E`). Not a full factorial cross with B.

---

## 2. Modeled Memory Accounting (`MemoryBudgetConfig` / `MemoryAccountant`)

At any simulation point with $L$ living organisms and $G_{\text{total}}$ cumulative genealogy entries recorded in `self.organisms` / `LineageTracker`:

$$
M_{\text{used}} = B_{\text{runtime}} + L \cdot B_{\text{org}} + \left(\sum_{i=1}^{L} \text{len}(g_i)\right) \cdot B_{\text{inst}} + G_{\text{total}} \cdot B_{\text{lineage}}
$$

Parameter values and provenance:

| Parameter | Value | Provenance | Meaning & Upper Bound |
| --- | ---: | --- | --- |
| `device_sram_reference_bytes` | `2,097,152 B` (2 MiB) | `DOCUMENTED` | From `dabao-sdk/bao1x.ld` (`SRAM LENGTH = 0x200000`); upper-bound physical reference only. |
| `total_budget_bytes` (Exps B, D) | `8,192 B` (8 KiB) | `EXPERIMENTAL` | Controlled experimental partition chosen inside 2 MiB SRAM to induce non-trivial selection pressure (~69% of Experiment A baseline seed peak memory footprint). |
| `runtime_overhead_bytes` | `512 B` | `ASSUMED` | Provisional static reserve for environment grid & scheduler state. |
| `organism_struct_bytes` | `64 B` | `ASSUMED` | Provisional fixed-size C struct metadata reserve per living organism. |
| `instruction_bytes` | `4 B` | `ASSUMED` | Provisional packed `Instruction(opcode, operand)` size. |
| `lineage_node_bytes` | `24 B` | `ASSUMED` | Provisional append-only genealogy record size per born organism (`id`, `parent_id`, `gen`, `birth_tick`, `death_tick`, `cause`). |

### Semantics of Memory Rejection

- **Offspring creation (`REPRODUCE`)**: Mutation (`mutate_genome`) runs first; then `MemoryAccountant.can_allocate_child(...)` checks whether `organism_struct_bytes + len(child_genome) * instruction_bytes + lineage_node_bytes` fits in the remaining budget. If not, the allocation is rejected (`memory_budget` failure reason), `allocation_failures` increments, no organism ID is burned, and `reproduction_energy_cost` is not deducted.
- **Lineage growth note**: Because lineage entries are modeled as append-only (`G_total`), dead organisms free their `organism_struct_bytes + genome_bytes`, while their `24 B` historical `LineageNode` remains counted. Under sustained turnover against an `8192 B` cap, cumulative genealogy growth gradually tightens the headroom remaining for living population and genome size.

---

## 3. Asymmetric Virtual Execution Costs (`ExecutionCostProfile`)

Metabolic survival energy (`energy_cost` and `basal_metabolic_cost`) remains untouched across all conditions. Experiment C and D replace uniform `InstructionSpec.virtual_cost` with an `EXPERIMENTAL` cost table and a `18`-unit/tick `virtual_budget_per_tick` limit:

| Opcode | Reference (`ASSUMED`) | Asymmetric (`EXPERIMENTAL`) | Rationale for Controlled Hypothesis |
| --- | ---: | ---: | --- |
| `NOOP`, `WAIT`, `HALT` | `1` | `1` | Minimal control / yield ops |
| `SKIP_IF` | `1` | `2` | Branch/condition check |
| `GATHER`, `METABOLIZE` | `2` | `3` | Local state/resource conversion |
| `SENSE` | `2` | `4` | Environment/neighbor query |
| `MOVE` | `3` | `7` | Grid occupancy & boundary update |
| `MUTATE` | `4` | `8` | Genome copy & edit |
| `REPRODUCE` | `5` | `10` | Offspring clone & placement |

Before decoding/charging energy for the next instruction in a tick, the interpreter checks:

`if (tick_virtual_cost + vcost) > virtual_budget_per_tick:` -> stop organism execution for this tick (`throttled_by_execution_budget = True`), leaving `pc` pointing to the unexecuted instruction for the next tick.

---

## 4. M1.2.1 / M1.2.2 Integrity Audit & Validation Findings

### 4.1 Category Distinction (Documented vs Model vs Software vs Emulator vs Unknown)

| Category | Verified Facts / Items |
| --- | --- |
| **Documented hardware properties** (`DOCUMENTED`) | Baochip-1x Dabao SRAM `2,097,152 B` (`0x200000`, `bao1x.ld`); boot1 / loader protocol & app region rules from `dabao-sdk` (used as an upper-bound reference only — `8192 B` is **not** Dabao SRAM capacity). |
| **Experimental model assumptions** (`ASSUMED` / `EXPERIMENTAL`) | `8192 B` (`8 KiB`) memory partition (`EXPERIMENTAL`); struct sizes `64 B/org`, `4 B/inst`, `24 B/lineage node`, `512 B` static reserve (`ASSUMED`); asymmetric (`1..10`) and uniform-capped (`4/op`) virtual costs and `18`-unit/tick budget (`EXPERIMENTAL`). |
| **Software observations** (`MEASURED` / simulated) | Host CPython `measured_wall_time_ms`; paired 30-seed shifts in final population, births, memory rejections, execution throttles, intra-tick memory peaks, and Shannon entropy across A–E. |
| **Emulator-supported behavior (M0.2)** | Unicorn-based RV32 instruction execution, SRAM/selected RRAM write sequence & MMIO/CSR `0xBC0`/`0xFC0`, UART capture (`docs/emulator_capability_matrix.md`). |
| **Unknown physical measurements** (`UNKNOWN`) | Physical Baochip-1x cycle timings (`mcycle`), instruction power/energy draw, TRNG throughput/entropy rate, BIO execution behavior, USB CDC throughput, and physical ReRAM endurance/power-loss persistence. |

### 4.2 Policy & Validation Results (Resolved in M1.2.2)

1. **24-byte `LineageNode` retention policy**: The `24 B` allocation per `LineageNode` in `MemoryAccountant` (`len(self.organisms) * 24 B`) is retained monotonically even after organism death (`living` releases `64 B + len(genome) * 4 B`). This intentionally models a **deliberately simplified monotonic-pressure in-RAM stress model** (an uncollected append-only genealogy arena), **not** reclaimed SRAM or persistent ReRAM archival.
2. **Intra-tick transient peak memory (Fixed in M1.2.2)**: `Simulation.step()` now updates `peak_memory_used_bytes` and `peak_memory_used_bytes_tick` immediately when each child allocation succeeds (`on_memory_allocated` inside `attempt_reproduction`), capturing transient peaks even before subsequent organism or parent deaths later in the same tick (`B` and `D` remain strictly `<= 8192 B`, while `A` rises slightly from `11638.7 B` end-of-tick to `11646.5 B` true intra-tick peak). Rejected allocations never alter peak memory.
3. **Throughput-Cap Isolation (`E − A` vs `C − E`)**: Using `B = 100,000` sign-flip permutations (`p >= 9.9999e-06`), throughput capping under `E` (`4/op`, `18/tick`) accounts for most of Condition C's primary diversity increase (`final_shannon_diversity` `E - A`: `+1.237` bits, `SD = 0.710`, `95% t-CI [+0.972, +1.502]`, `d_z = +1.742`, Holm $p_{\text{perm}} = 2.00 \times 10^{-5}$ / $5.00 \times 10^{-5}$ for `m=2`/`m=5`). Adding asymmetric relative opcode weights (`C - E`) produces a non-significant `+0.118` bits (`SD = 0.721`, `95% t-CI [-0.152, +0.387]`, $p_{\text{perm}} = 0.388$) on Shannon diversity, while shifting exploratory execution metrics (`total_instructions_executed` `-1181.7`, $p_{\text{perm}} = 1.00 \times 10^{-5}$; `reproduction_success_rate` `+0.010`, $p_{\text{perm}} = 3.00 \times 10^{-5}$; `final_mean_genome_length` `+0.255`, uncorrected $p_{\text{perm}} = 0.0109$). Sample skewness is not treated as proof of normality.
4. **Execution Observability (Resolved in M1.2.2)**: `TickMetrics` and `SimulationSummary` now distinguish `instructions_attempted == instructions_executed + instructions_blocked_by_budget + instructions_rejected_by_energy` alongside per-opcode `throttled_instruction_counts` and `energy_rejected_instruction_counts`.

---

## 5. Known Assumptions & Limitations

1. **Not measured silicon metrics**: Python heap usage, object overhead, and `measured_wall_time_ms` are host CPython measurements. Modeled bytes (`ASSUMED` / `EXPERIMENTAL`) and virtual execution costs (`EXPERIMENTAL`) are **not** measured Baochip-1x cycle counts (`mcycle`) or linker `.bss/.data` footprints.
2. **Append-only lineage vs bounded ring buffer**: Keeping every historical `LineageNode` in the modeled byte budget (`24 B * all_organisms`) creates secular memory depletion over long runs. A C99 embedded implementation will either cap history in a fixed ring buffer or offload records externally.
3. **No hardware peripherals modeled**: TRNG, BIO co-processors, USB CDC, and physical ReRAM endurance/power-loss persistence are deliberately excluded in Milestone 1.2 (validated separately as absent/partial in M0.2 emulator assessment).
4. **Fixed experimental budget points**: Results depend on the chosen `8192 B` partition and `18`-unit/tick cap; parameter sweeps across tighter or looser budgets are straightforward with `run_m12_experiments.py`.
