# PALIMPSEST Milestone 1.2 / 1.2.2 — Controlled Substrate-Pressure Report

Paired comparison across 30 matched random seeds (`[20261215, 1001..1029]`, 120 ticks each, identical initial founder genomes and environment configuration).

> **Provenance Notice**: Modeled memory byte sizes (`ASSUMED`) and asymmetric / capped virtual execution costs (`EXPERIMENTAL`) are controlled simulation parameters, **not** physical Baochip/Dabao hardware measurements. The documented Dabao SRAM size (`2,097,152 B`) is used strictly as an upper bound.

## 1. Experimental Conditions

- **A_SOFTWARE_REFERENCE**: Unconstrained M1.1 baseline with uniform virtual costs and no modeled byte cap.
- **B_MEMORY_CONSTRAINED**: Explicit modeled 8192 B state budget (512 B runtime + 64 B/org + 4 B/inst + 24 B/lineage node); uniform virtual costs.
- **C_EXECUTION_CONSTRAINED**: Experimental asymmetric virtual execution costs with a 18-unit/tick per-organism budget; metabolic energy costs remain unchanged; memory unbounded.
- **D_COMBINED_PRESSURE**: Combines the 8192 B memory budget and 18-unit asymmetric execution cap.
- **E_UNIFORM_CAPPED**: Uniform experimental virtual execution cost (4 units across all opcodes, matching the 4.0 unweighted mean of Condition C) under the same 18-unit/tick budget; metabolic energy costs and unbounded memory match A and C.

## 2. Aggregate Summary Across 30 Matched Seeds

| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform Exec (4/op, 18/tick) |
|---|---:|---:|---:|---:|---:|
| Survival rate | 30/30 (100%) | 30/30 (100%) | 30/30 (100%) | 30/30 (100%) | 30/30 (100%) |
| Final population | 63.30 +- 0.88 | 40.73 +- 1.41 | 63.53 +- 0.57 | 42.63 +- 1.47 | 63.57 +- 0.57 |
| Peak population | 64.00 +- 0.00 | 61.97 +- 0.56 | 64.00 +- 0.00 | 62.23 +- 0.57 | 64.00 +- 0.00 |
| Total births | 191.30 +- 13.92 | 138.40 +- 5.49 | 167.70 +- 13.01 | 128.83 +- 5.46 | 164.47 +- 12.13 |
| Total deaths | 144.00 +- 14.11 | 113.67 +- 6.82 | 120.17 +- 13.13 | 102.20 +- 6.82 | 116.90 +- 12.32 |
| Total mutations | 244.43 +- 59.83 | 205.53 +- 55.82 | 295.90 +- 97.90 | 224.20 +- 66.13 | 269.80 +- 84.61 |
| Repro success rate | 0.0387 +- 0.0033 | 0.0286 +- 0.0020 | 0.0624 +- 0.0074 | 0.0564 +- 0.0056 | 0.0526 +- 0.0077 |
| Final mean genome length | 8.07 +- 0.08 | 8.07 +- 0.09 | 8.34 +- 0.28 | 8.19 +- 0.16 | 8.09 +- 0.45 |
| Final max genome length | 9.20 +- 0.41 | 9.10 +- 0.55 | 9.77 +- 0.68 | 9.43 +- 0.50 | 9.53 +- 0.73 |
| Final unique genomes | 21.73 +- 3.22 | 15.93 +- 3.12 | 31.30 +- 4.59 | 21.77 +- 2.85 | 29.63 +- 5.08 |
| Final Shannon entropy (bits) | 2.837 +- 0.447 | 2.817 +- 0.538 | 4.192 +- 0.396 | 3.691 +- 0.367 | 4.074 +- 0.624 |
| Max lineage depth | 6.07 +- 0.64 | 5.77 +- 0.97 | 7.03 +- 0.93 | 5.80 +- 0.55 | 7.00 +- 0.87 |
| Peak memory used (bytes) | 11646.5 +- 330.7 | 8192.0 +- 0.0 | 11153.2 +- 312.1 | 8192.0 +- 0.0 | 11010.0 +- 341.3 |
| Peak memory utilization | n/a | 1.000 +- 0.000 | n/a | 1.000 +- 0.000 | n/a |
| Memory allocation failures | 0.0 +- 0.0 | 4389.2 +- 270.1 | 0.0 +- 0.0 | 2041.0 +- 141.7 | 0.0 +- 0.0 |
| Exec budget utilization | n/a | n/a | 0.724 +- 0.023 | 0.736 +- 0.016 | 0.733 +- 0.021 |
| Exec budget throttles | 0.0 +- 0.0 | 0.0 +- 0.0 | 3695.8 +- 384.0 | 3058.1 +- 239.9 | 4127.0 +- 461.0 |
| Instructions attempted | 46798.4 +- 1070.6 | 39803.3 +- 1424.2 | 26321.4 +- 978.0 | 22293.5 +- 668.2 | 27934.4 +- 1123.8 |
| Instructions executed | 46792.0 +- 1069.9 | 39799.1 +- 1424.4 | 22622.1 +- 854.6 | 19232.6 +- 529.0 | 23803.8 +- 736.2 |
| Blocked by exec budget | 0.0 +- 0.0 | 0.0 +- 0.0 | 3695.8 +- 384.0 | 3058.1 +- 239.9 | 4127.0 +- 461.0 |
| Rejected by energy | 6.5 +- 2.6 | 4.2 +- 1.9 | 3.5 +- 2.4 | 2.9 +- 1.8 | 3.5 +- 2.0 |
| Virtual cost / organism-tick | 14.00 +- 0.33 | 15.02 +- 0.55 | 13.03 +- 0.41 | 13.25 +- 0.28 | 13.19 +- 0.38 |
| Cumulative virtual cost | 102087.4 +- 2442.4 | 89006.9 +- 3174.5 | 93796.7 +- 3224.7 | 79939.5 +- 2459.0 | 95215.3 +- 2944.8 |
| Measured host time (ms) | 696.74 +- 90.37 | 811.31 +- 66.90 | 520.67 +- 62.44 | 546.04 +- 31.32 | 517.31 +- 60.40 |

## 3. Baseline Seed `20261215` Direct Comparison

| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform Exec (4/op, 18/tick) |
|---|---:|---:|---:|---:|---:|
| Final population | 64 | 41 | 63 | 45 | 64 |
| Peak population | 64 | 62 | 64 | 63 | 64 |
| Total births | 200 | 138 | 167 | 123 | 155 |
| Total deaths | 152 | 113 | 120 | 94 | 107 |
| Total mutations | 277 | 249 | 249 | 206 | 203 |
| Final mean genome length | 8.12 | 8.00 | 8.21 | 7.96 | 8.48 |
| Final Shannon entropy | 2.603 | 2.633 | 4.729 | 3.620 | 4.052 |
| Max lineage depth | 6 | 5 | 6 | 6 | 6 |
| Peak memory (bytes) | 11872 | 8192 | 11100 | 8192 | 10884 |
| Memory alloc failures | 0 | 4310 | 0 | 2240 | 0 |
| Exec throttles | 0 | 0 | 3300 | 2997 | 4172 |
| Insns attempted | 46865 | 39641 | 25073 | 22504 | 29082 |
| Insns executed | 46857 | 39636 | 21772 | 19506 | 24909 |
| Blocked by budget | 0 | 0 | 3300 | 2997 | 4172 |
| Rejected by energy | 8 | 5 | 1 | 1 | 1 |
| Cumulative virtual cost | 103033 | 89085 | 91425 | 82078 | 99636 |

## 4. Paired Differences (`vs A` and `C - E` Isolation)

| Metric | B - A | C - A | D - A | E - A (Throughput Cap) | C - E (Asymmetric Weight) |
|---|---:|---:|---:|---:|---:|
| Final population | -22.57 +- 1.43 | +0.23 +- 1.04 | -20.67 +- 1.65 | +0.27 +- 0.94 | -0.03 +- 0.81 |
| Total births | -52.90 +- 11.20 | -23.60 +- 16.96 | -62.47 +- 14.20 | -26.83 +- 17.44 | +3.23 +- 16.89 |
| Final mean genome length | +0.01 +- 0.09 | +0.28 +- 0.28 | +0.12 +- 0.17 | +0.03 +- 0.45 | +0.25 +- 0.52 |
| Final Shannon entropy | -0.020 +- 0.733 | +1.355 +- 0.679 | +0.854 +- 0.634 | +1.237 +- 0.710 | +0.118 +- 0.721 |
| Max lineage depth | -0.30 +- 1.09 | +0.97 +- 1.16 | -0.27 +- 0.91 | +0.93 +- 1.01 | +0.03 +- 1.25 |
| Peak memory (bytes) | -3454.5 +- 330.7 | -493.3 +- 404.9 | -3454.5 +- 330.7 | -636.5 +- 442.0 | +143.2 +- 417.1 |
| Virtual cost / org-tick | +1.02 +- 0.52 | -0.97 +- 0.63 | -0.75 +- 0.50 | -0.81 +- 0.50 | -0.16 +- 0.53 |

## 5. Reproduction Failure & Throttled Opcode Breakdown (Pooled Across 30 Seeds)

| Reason | A | B | C | D | E |
|---|---:|---:|---:|---:|---:|
| `already_reproduced` | 327 | 342 | 0 | 0 | 186 |
| `low_age` | 2798 | 2913 | 642 | 612 | 641 |
| `low_energy` | 9681 | 5545 | 5119 | 2508 | 5399 |
| `max_population` | 130190 | 811 | 70435 | 706 | 83972 |
| `memory_budget` | 0 | 131677 | 0 | 61231 | 0 |

### Throttled Opcodes Blocked by Execution Budget (Pooled Across 30 Seeds)

| Opcode | A | B | C | D | E |
|---|---:|---:|---:|---:|---:|
| `GATHER` | 0 | 0 | 4423 | 3261 | 10490 |
| `HALT` | 0 | 0 | 2111 | 1342 | 2636 |
| `METABOLIZE` | 0 | 0 | 4960 | 3736 | 11725 |
| `MOVE` | 0 | 0 | 9241 | 6270 | 6771 |
| `MUTATE` | 0 | 0 | 3534 | 2895 | 565 |
| `NOOP` | 0 | 0 | 290 | 135 | 2022 |
| `REPRODUCE` | 0 | 0 | 18887 | 12299 | 10027 |
| `SENSE` | 0 | 0 | 4928 | 3784 | 10906 |
| `SKIP_IF` | 0 | 0 | 62333 | 57887 | 67785 |
| `WAIT` | 0 | 0 | 166 | 133 | 883 |

## 6. M1.2.2 Statistical Validation & Mechanistic Isolation

Recomputed from raw per-seed records in `m12_results.json` (`n = 30`, `df = 29`; max aggregate discrepancy `0.0e+00`). Monte Carlo sign-flip permutation uses `B = 100,000` resamples (`p = (c + 1)/(B + 1)` with resolution and non-zero lower bound `9.99990e-06`). Sample skewness is not treated as proof of normality.

### 6.1 Primary Outcome: Final Shannon Entropy (`final_shannon_diversity`, bits)

| Contrast | Mean Diff (SD) | 95% $t$-CI | Bootstrap 95% CI | Cohen $d_z$ | $p_t$ | Wilcoxon $p_W$ | $p_{\text{perm}}$ (`ge_count`) | Holm $p_{\text{perm}}$ (`m=2` / `m=5`) |
|---|---:|---|---|---:|---:|---:|---:|---:|
| `E_minus_A` | `+1.237` (`0.710`) | `[+0.972, +1.502]` | `[+0.975, +1.475]` | `+1.742` | `1.90e-10` | `6.04e-06` | `1.00e-05 (0)` | `2.00e-05 / 5.00e-05` |
| `C_minus_E` | `+0.118` (`0.721`) | `[-0.152, +0.387]` | `[-0.124, +0.380]` | `+0.163` | `3.79e-01` | `8.37e-01` | `3.88e-01 (38836)` | `3.88e-01 / 7.77e-01` |
| `C_minus_A` | `+1.355` (`0.679`) | `[+1.102, +1.608]` | `[+1.115, +1.599]` | `+1.997` | `8.35e-12` | `1.83e-06` | `1.00e-05 (0)` | `— / 5.00e-05` |
| `B_minus_A` | `-0.020` (`0.733`) | `[-0.294, +0.254]` | `[-0.281, +0.236]` | `-0.027` | `8.82e-01` | `8.69e-01` | `8.81e-01 (88076)` | `— / 8.81e-01` |
| `D_minus_A` | `+0.854` (`0.634`) | `[+0.617, +1.090]` | `[+0.624, +1.071]` | `+1.345` | `4.06e-08` | `1.18e-05` | `1.00e-05 (0)` | `— / 5.00e-05` |

### 6.2 Exploratory Mechanistic Contrasts (`E - A` vs `C - E`, Uncorrected)

| Metric (Exploratory) | E − A (Throughput Cap) | $d_z$ (`E−A`) | C − E (Asymmetric Weighting) | $d_z$ (`C−E`) | $p_{\text{perm}}$ (`C−E`) |
|---|---:|---:|---:|---:|---:|
| `final_population` | `+0.267` (`0.944`) | `+0.282` | `-0.033` (`0.809`) | `-0.041` | `1.00e+00` |
| `total_births` | `-26.833` (`17.440`) | `-1.539` | `+3.233` (`16.888`) | `+0.191` | `3.09e-01` |
| `total_mutations` | `+25.367` (`87.112`) | `+0.291` | `+26.100` (`123.363`) | `+0.212` | `2.56e-01` |
| `reproduction_success_rate` | `+0.014` (`0.008`) | `+1.804` | `+0.010` (`0.010`) | `+0.993` | `3.00e-05` |
| `final_mean_genome_length` | `+0.025` (`0.454`) | `+0.056` | `+0.255` (`0.520`) | `+0.489` | `1.09e-02` |
| `final_unique_genomes` | `+7.900` (`6.008`) | `+1.315` | `+1.667` (`6.321`) | `+0.264` | `1.69e-01` |
| `max_lineage_depth` | `+0.933` (`1.015`) | `+0.920` | `+0.033` (`1.245`) | `+0.027` | `1.00e+00` |
| `total_instructions_executed` | `-22988.133` (`1269.679`) | `-18.105` | `-1181.700` (`1068.513`) | `-1.106` | `1.00e-05` |
| `total_instructions_blocked_by_budget` | `+4127.000` (`461.049`) | `+8.951` | `-431.233` (`567.545`) | `-0.760` | `3.80e-04` |

### 6.3 Evidence Boundaries (M1.2.2)

- **Documented Dabao specs (`DOCUMENTED`)**: `2,097,152 B` SRAM (`dabao-sdk/bao1x.ld`), memory regions, boot1 protocol.
- **Assumed memory weights (`ASSUMED`)**: `512 B` static, `64 B/org`, `4 B/inst`, `24 B/lineage node` append-only stress arena (`8192 B` `EXPERIMENTAL` cap != physical SRAM).
- **Experimental execution profiles (`EXPERIMENTAL`)**: Condition C asymmetric costs (`1..10`) and Condition E uniform costs (`4/op`), both under `18`-unit/tick cap.
- **Software observations (`MEASURED` / simulated)**: Host wall time (`ms`), paired outcomes across A–E, exact intra-tick transient memory peaks, and per-opcode throttle telemetry.
- **Emulator-supported behavior (M0.2)**: Unicorn RV32 execution, SRAM/selected RRAM write sequence validation, CSR `0xBC0`/`0xFC0`, UART capture ([emulator_capability_matrix.md](file:///C:/Users/Moiz/Desktop/PALIMPSEST/docs/emulator_capability_matrix.md)).
- **Unknown physical measurements (`UNKNOWN`)**: Silicon `mcycle` instruction timings, power/energy draw, TRNG entropy rate, BIO execution, USB CDC throughput, physical ReRAM persistence.
