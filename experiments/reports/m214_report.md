# PALIMPSEST Milestone 2.1.4 — 30-Seed Cross-Language Statistical Validation (`PAL_PRNG_PCG32_V1`)

Executed **30 matched seeds** x **5 conditions** = **150 independent ecosystem runs** (`120` ticks max each) in both **RV32 C99 (`BaochipRig`)** and **Python (`Simulation` + `PAL_PRNG_PCG32_V1`)**.

> **Deterministic Conformance Pre-Condition**: Every single reported run passed bit-exact C99-vs-Python equality across final PCG32 `(state, inc)`, population, births, deaths, mutations, genomes, cell resources, modeled memory usage/peaks, virtual costs, and per-opcode counters prior to statistical aggregation. Total RV32 instructions emulated across all runs: `8,762,178,709` (`0` violations).

> **Provenance Notice**: BaochipRig is a Unicorn RV32 functional emulator. Modeled memory weights (`ASSUMED`) and asymmetric/capped virtual execution weights (`EXPERIMENTAL`) are software parameters, not physical silicon latency.

## 1. Aggregate Distributions Across Conditions (`mean +- stdev`, `median`)

| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform (4/op, 18/tick) |
|---|---:|---:|---:|---:|---:|
| Survival | 30/30 | 30/30 | 30/30 | 30/30 | 30/30 |
| Final population | 63.60 +- 0.56 (med 64.00) | 41.20 +- 1.10 (med 41.00) | 63.47 +- 0.57 (med 63.50) | 42.33 +- 1.27 (med 42.00) | 63.60 +- 0.67 (med 64.00) |
| Peak population | 64.00 +- 0.00 (med 64.00) | 62.13 +- 0.43 (med 62.00) | 64.00 +- 0.00 (med 64.00) | 62.17 +- 0.46 (med 62.00) | 64.00 +- 0.00 (med 64.00) |
| Total births | 184.97 +- 10.39 (med 183.50) | 136.03 +- 4.36 (med 136.00) | 166.33 +- 8.91 (med 166.00) | 131.03 +- 4.90 (med 130.00) | 167.73 +- 10.63 (med 166.00) |
| Total deaths | 137.37 +- 10.35 (med 136.00) | 110.83 +- 5.38 (med 111.00) | 118.87 +- 9.16 (med 118.00) | 104.70 +- 6.04 (med 103.50) | 120.13 +- 10.80 (med 118.50) |
| Total mutations | 226.97 +- 53.33 (med 219.00) | 192.20 +- 35.64 (med 193.50) | 279.40 +- 71.31 (med 272.00) | 220.77 +- 54.77 (med 214.50) | 305.57 +- 112.25 (med 287.00) |
| Final mean energy | 43.15 +- 2.61 (med 43.67) | 50.36 +- 1.97 (med 50.30) | 55.26 +- 2.95 (med 54.94) | 52.14 +- 2.52 (med 52.79) | 54.42 +- 4.03 (med 55.33) |
| Final mean genome len | 8.09 +- 0.09 (med 8.09) | 8.05 +- 0.11 (med 8.03) | 8.40 +- 0.33 (med 8.37) | 8.13 +- 0.17 (med 8.14) | 8.13 +- 0.31 (med 8.10) |
| Final unique genomes | 20.20 +- 3.37 (med 21.00) | 16.77 +- 2.62 (med 16.00) | 30.93 +- 4.12 (med 31.00) | 21.37 +- 3.61 (med 21.00) | 29.30 +- 4.79 (med 28.50) |
| Final Shannon entropy (bits) | 2.720 +- 0.460 (med 2.724) | 2.884 +- 0.427 (med 2.741) | 4.227 +- 0.378 (med 4.208) | 3.635 +- 0.518 (med 3.653) | 4.095 +- 0.410 (med 4.094) |
| Max lineage depth | 6.00 +- 1.08 (med 6.00) | 5.43 +- 0.82 (med 5.00) | 6.90 +- 0.96 (med 7.00) | 5.63 +- 0.67 (med 6.00) | 7.10 +- 1.06 (med 7.00) |
| Peak memory (bytes) | 11500.8 +- 250.4 (med 11456.0) | 8191.9 +- 0.7 (med 8192.0) | 11132.9 +- 189.5 (med 11124.0) | 8192.0 +- 0.0 (med 8192.0) | 11099.9 +- 290.6 (med 11062.0) |
| Memory alloc failures | 0.0 +- 0.0 (med 0.0) | 4284.3 +- 285.2 (med 4228.0) | 0.0 +- 0.0 (med 0.0) | 1982.0 +- 114.6 (med 1990.0) | 0.0 +- 0.0 (med 0.0) |
| Exec throttles | 0.0 +- 0.0 (med 0.0) | 0.0 +- 0.0 (med 0.0) | 3637.7 +- 349.1 (med 3613.0) | 2968.0 +- 175.4 (med 2965.5) | 4096.1 +- 404.1 (med 4192.0) |
| Virtual cost / org-tick | 14.03 +- 0.36 (med 14.02) | 14.80 +- 0.48 (med 14.77) | 12.96 +- 0.38 (med 12.95) | 13.08 +- 0.30 (med 13.12) | 12.99 +- 0.44 (med 13.05) |
| Cumulative virtual cost | 102380.0 +- 2718.3 (med 102300.0) | 88685.9 +- 3343.1 (med 88760.5) | 93276.3 +- 2964.3 (med 93323.0) | 78600.9 +- 2061.1 (med 78875.5) | 93662.5 +- 3406.2 (med 94130.0) |
| Total resources consumed | 25136.1 +- 65.3 (med 25130.5) | 24991.3 +- 77.7 (med 24997.0) | 19309.7 +- 1668.9 (med 18896.0) | 16437.5 +- 1234.5 (med 16337.5) | 20269.1 +- 1503.6 (med 20509.5) |

## 2. Primary Outcome: Final Shannon Diversity (`bits`) Paired Inference

| Comparison | Mean Delta | 95% CI | Cohen's `dz` | Perm `p` (`50,000` iter) | Holm-Adj `p` | Wilcoxon `p` |
|---|---:|---:|---:|---:|---:|---:|
| B - A (Memory 8192 B) | +0.1633 +- 0.6486 | [-0.0789, +0.4055] | +0.252 | 0.17824 | 0.34263 | 0.28948 |
| C - A (Asymmetric Exec) | +1.5063 +- 0.6624 | [+1.2590, +1.7537] | +2.274 | 2e-05 | 9.9998e-05 | 1.7344e-06 |
| D - A (Combined Pressure) | +0.9146 +- 0.8111 | [+0.6117, +1.2175] | +1.128 | 2e-05 | 9.9998e-05 | 4.4493e-05 |
| E - A (Uniform Cap) | +1.3746 +- 0.5874 | [+1.1553, +1.5940] | +2.340 | 2e-05 | 9.9998e-05 | 1.7344e-06 |
| C - E (Asymmetric Weight Isolation) | +0.1317 +- 0.5161 | [-0.0610, +0.3244] | +0.255 | 0.17132 | 0.34263 | 0.22888 |

## 3. Exploratory Paired Comparisons (Mean Delta, 95% CI, Permutation `p`)

| Metric | B - A | C - A | D - A | E - A | C - E |
|---|---:|---:|---:|---:|---:|
| Final population | -22.40 [-22.83, -21.97] (p=2e-05) | -0.13 [-0.41, +0.14] (p=0.46) | -21.27 [-21.79, -20.74] (p=2e-05) | +0.00 [-0.33, +0.33] (p=1) | -0.13 [-0.47, +0.20] (p=0.557) |
| Total births | -48.93 [-53.01, -44.85] (p=2e-05) | -18.63 [-23.55, -13.71] (p=2e-05) | -53.93 [-58.18, -49.69] (p=2e-05) | -17.23 [-22.14, -12.33] (p=2e-05) | -1.40 [-6.91, +4.11] (p=0.618) |
| Total mutations | -34.77 [-49.23, -20.31] (p=4e-05) | +52.43 [+18.52, +86.34] (p=0.00392) | -6.20 [-34.51, +22.11] (p=0.658) | +78.60 [+34.99, +122.21] (p=0.00056) | -26.17 [-74.26, +21.93] (p=0.278) |
| Final mean genome len | -0.04 [-0.10, +0.01] (p=0.115) | +0.31 [+0.18, +0.43] (p=6e-05) | +0.04 [-0.03, +0.12] (p=0.269) | +0.04 [-0.09, +0.17] (p=0.522) | +0.26 [+0.09, +0.44] (p=0.0041) |
| Max lineage depth | -0.57 [-1.11, -0.02] (p=0.0551) | +0.90 [+0.35, +1.45] (p=0.00354) | -0.37 [-0.83, +0.10] (p=0.158) | +1.10 [+0.58, +1.62] (p=0.0003) | -0.20 [-0.75, +0.35] (p=0.544) |
| Peak memory (bytes) | -3308.9 [-3402.4, -3215.5] (p=2e-05) | -367.9 [-479.9, -255.9] (p=2e-05) | -3308.8 [-3402.3, -3215.3] (p=2e-05) | -400.9 [-530.3, -271.6] (p=2e-05) | +33.1 [-113.4, +179.5] (p=0.654) |
| Cumulative virtual cost | -13694.1 [-14869.9, -12518.3] (p=2e-05) | -9103.7 [-10708.2, -7499.3] (p=2e-05) | -23779.1 [-25183.3, -22374.8] (p=2e-05) | -8717.5 [-9960.5, -7474.4] (p=2e-05) | -386.3 [-2146.1, +1373.5] (p=0.664) |
| Resources consumed | -144.8 [-161.2, -128.4] (p=2e-05) | -5826.5 [-6449.2, -5203.7] (p=2e-05) | -8698.6 [-9159.1, -8238.1] (p=2e-05) | -4867.1 [-5434.2, -4300.0] (p=2e-05) | -959.4 [-1657.7, -261.1] (p=0.00848) |
