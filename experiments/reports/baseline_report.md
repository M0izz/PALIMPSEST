# PALIMPSEST Milestone 1.1 — Baseline Software Simulation Report

> **Note:** This experiment ran exclusively in software (`SOFTWARE_REFERENCE` profile). Simulated virtual execution costs are abstract VM cost units, NOT Baochip-1x hardware cycles.

## Configuration

- **Seed**: `20261215`
- **Hardware Profile**: `SOFTWARE_REFERENCE`
- **Grid**: `10x10` (cell capacity `3`, max population `64`)
- **Ticks Requested / Executed**: `120` / `120`
- **Initial Population**: `16` (`8` baseline foragers + `8` exploratory mutators)
- **Mutation Rate**: `0.06` (substitution, insertion, deletion within `[1, 64]`)

## Aggregate Outcomes

- **Final Population**: `64` (peak `64`, extinct tick: `None`)
- **Total Births / Deaths**: `200` / `152`
- **Total Mutations Recorded**: `277`
- **Max Generation / Lineage Depth**: `6` / `6`
- **Final Mean Lifespan (Deceased)**: `32.50` ticks
- **Final Genome Length Distribution**: `{7: 2, 8: 53, 9: 8, 10: 1}`
- **Cumulative Virtual Execution Cost**: `103033` units
- **Resources Consumed / Replenished**: `25160` / `23840`
- **Measured Host Wall-Clock Time**: `814.32` ms

## Sampled Timeline

| Tick | Pop | Births | Deaths | Mean E | Median E | Unique Genomes | Shannon (bits) | Max Depth | Virtual Cost | Host Time (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 16 | 0 | 0 | 33.00 | 33.00 | 8 | 2.375 | 0 | 288 | 2.370 |
| 19 | 64 | 1 | 0 | 48.89 | 62.00 | 30 | 3.543 | 3 | 846 | 5.364 |
| 39 | 62 | 0 | 2 | 45.35 | 53.00 | 24 | 3.018 | 3 | 842 | 6.093 |
| 59 | 54 | 0 | 10 | 45.07 | 57.00 | 21 | 3.014 | 4 | 903 | 5.470 |
| 79 | 63 | 0 | 1 | 36.95 | 30.00 | 21 | 2.930 | 5 | 926 | 5.570 |
| 99 | 64 | 1 | 0 | 41.64 | 46.50 | 21 | 2.762 | 5 | 936 | 6.109 |
| 119 | 64 | 1 | 0 | 40.28 | 43.00 | 20 | 2.603 | 6 | 940 | 6.103 |

## Cohort Summary by Generation

| Generation | Total Born | Living | Mean Deceased Lifespan | Reproductions | Mutations |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 16 | 0 | 45.75 | 54 | 61 |
| 1 | 54 | 0 | 38.70 | 47 | 108 |
| 2 | 47 | 7 | 32.17 | 40 | 45 |
| 3 | 40 | 21 | 30.05 | 42 | 19 |
| 4 | 42 | 24 | 11.72 | 14 | 31 |
| 5 | 14 | 9 | 9.80 | 3 | 6 |
| 6 | 3 | 3 | 0.00 | 0 | 7 |

## Cumulative Instruction Execution Counts

| Instruction | Executions |
| --- | ---: |
| `GATHER` | 6939 |
| `HALT` | 6124 |
| `METABOLIZE` | 6942 |
| `MOVE` | 6733 |
| `MUTATE` | 151 |
| `NOOP` | 484 |
| `REPRODUCE` | 5459 |
| `SENSE` | 6540 |
| `SKIP_IF` | 6960 |
| `WAIT` | 525 |
