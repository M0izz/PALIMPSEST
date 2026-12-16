# PALIMPSEST — Phase IX: Experimental Methodology & Research Paper Outline

## 1. Execution Platform Matrix & Comparison Rules

| Target | Execution Model | Role in Programme | Validated Scope | Limitations / Boundaries |
| --- | --- | --- | --- | --- |
| **Python Reference (`Simulation`)** | Host CPU, CPython `3.14` | Authoritative behavioural specification & rapid hypothesis sweep | `M1.1`, `M1.2` (`MT19937`), `M2.1.4` (`PAL_PRNG_PCG32_V1`), `pytest` | Host wall time reflects Python interpreter dispatch (`time.perf_counter`), NOT embedded hardware speed. |
| **RV32 C99 on `BaochipRig`** | Unicorn RV32 functional emulator (`build_rv32.ps1`, `-Os`) | Bit-exact ISA verification, BSS/stack validation & MMIO watcher safety | `140+35+29+36+23+29` unit tests + HAL/checkpoint/observer suite + `M2.1.4` parity | `BaochipRig` counts functional instructions (`insns`) and hooks code in Python (`~590k insns/s`); zero cache-miss latency, zero TRNG, zero BIO execution, zero physical ReRAM wear/tear. |
| **Physical Dabao (A0, `COM6`)** | 350 MHz VexRiscv + SCE + ReRAM + BIO | Future hardware validation target | Read-only bootloader identification only (`VID 0x1D50, PID 0x6196`) | **BLOCKED BY AUTHORIZATION** (`DEVELOPER_MODE == 0`); never execute or cite physical measurements as observed. |

**Ironclad Attribution Rule**: Separate measured host wall-clock / emulator instruction counts (`rig.insns`) from virtual execution cost units (`EXPERIMENTAL`) and modeled byte caps (`ASSUMED`). Never claim hardware speedup from Unicorn instruction timings.

---

## 2. Measured Micro-Benchmarks & Resource Footprint

- **Python (`PAL_PRNG_PCG32_V1`, seed `20261215`, 120 ticks)**: ~`680–880 ms` per single 120-tick run (`pcg32_baseline_report.md`).
- **RV32 `BaochipRig` (`m214_batch.elf`, seed `20261215`, Conditions `A..E` = 5 x 120 ticks)**: `291,701,322` total RV32 instructions emulated across the 5 matched runs (~`58.3M` insns per 120-tick run average), `0` memory/CSR violations.
- **Static Embedded Memory Footprint**: `sizeof(pal_sim_t) = 136,576 B`, `m214_batch.elf .text = 33,232 B`, max reachable static stack `5,472 B` (vs `8,192 B` default hardware stack in `bao1x.ld`/`bao1x_mmu.ld`).
- **Dual-Slot Checkpoint Size (`test_platform.elf`)**: Live serialization overhead + latency measured directly inside `BaochipRig` (verified bit-exact continuation after interrupted 4-stage ReRAM commits).

---

## 3. Research Paper Structure (Draft Outline)

1. **Abstract**: Posing the thesis *"An artificial ecology shaped by the silicon it inhabits"*; contrasting unconstrained digital evolution with bounded-SRAM and asymmetric-execution-budget substrates across matched `PAL_PRNG_PCG32_V1` seeds verified identically in Python and bare-metal RV32 C99.
2. **Motivation**: Most ALife systems abstract hardware constraints away behind unbounded heap objects and uniform instruction pricing. Embedded SoCs impose hard memory ceilings, heterogeneous instruction latencies, and page-oriented persistent state constraints.
3. **Related Work**: Digital organism systems (Tierra, Avida, Aevol-class bounded VMs) and deterministic cross-language embedded simulation verification *(citations limited cleanly to verified architectural lineage in `docs/` without fabricating external bibliographies)*.
4. **System Architecture**: 10-opcode bounded VM (`NOOP`..`HALT`), spatial cell competition & renewal, explicit `PAL_PRNG_PCG32_V1` cross-language contract, zero-heap static arenas (`pal_sim_t`), HAL & crash-safe `32 B`-page ReRAM persistence (`pal_checkpoint`).
5. **Experimental Methodology**: Five matched conditions (`A` Reference, `B` 8,192 B Memory Cap, `C` Asymmetric Exec 18/tick, `D` Combined `B+C`, `E` Uniform Exec Cost 4/op Capped at 18/tick) across `30` matched seeds (`[20261215, 1001..1029]`), isolating throughput ceiling (`E - A`) from opcode weighting asymmetry (`C - E`), analyzed with 95% t-CIs, Cohen's `dz`, paired permutation tests, Wilcoxon signed-rank tests, and Holm-Bonferroni correction after mandatory bit-exact C-vs-Python state verification.
6. **Results** (from verified [m214_results.json](../experiments/reports/m214_results.json) and [m214_report.md](../experiments/reports/m214_report.md) across `30` matched seeds x `5` conditions = `150` bit-exact C99/Python runs totaling `8,762,178,709` RV32 instructions with `0` emulator violations):
   - *Survival*: `30/30` seeds survived across all five conditions (`A`–`E`).
   - *Memory Constraint Effect (`B - A`, `8,192 B` cap)*: Final population dropped sharply (`41.20 +- 1.10` vs `63.60 +- 0.56`, delta `-22.40`, `p = 2e-05`), and births declined (`-48.93`, `p = 2e-05`), while Shannon diversity shift (`+0.1633 bits`, 95% CI `[-0.0789, +0.4055]`, `dz = +0.252`, Holm `p = 0.34263`) was not statistically significant.
   - *Execution Throughput Ceiling Effect (`E - A`, uniform `4/op`, budget `18/tick`)*: Increased final Shannon diversity substantially (`4.095 +- 0.410` vs `2.720 +- 0.460`, delta `+1.3746 bits`, 95% CI `[+1.1553, +1.5940]`, `dz = +2.340`, Holm `p = 9.9998e-05`) while lowering cumulative resources consumed (`-4867.1`, `p = 2e-05`) and total births (`-17.23`, `p = 2e-05`).
   - *Asymmetric Execution Pressure (`C - A` and `C - E` Isolation)*: Condition `C` achieved `4.227 +- 0.378` bits (`+1.5063 bits` vs `A`, `dz = +2.274`, Holm `p = 9.9998e-05`), whereas `C - E` was `+0.1317 bits` (95% CI `[-0.0610, +0.3244]`, `dz = +0.255`, Holm `p = 0.34263`). Under `PAL_PRNG_PCG32_V1`, throughput limitation (`E - A`) accounts for the dominant share of the Shannon diversity increase, while asymmetric opcode costs produced exploratory differences in final mean genome length (`+0.26`, `p = 0.0041`) and resources consumed (`-959.4`, `p = 0.00848`).
   - *Combined Substrate Pressure (`D - A`)*: Bounded final population to `42.33 +- 1.27` (`-21.27`, `p = 2e-05`) while retaining an elevated Shannon diversity gain (`3.635 +- 0.518` vs `2.720 +- 0.460`, `+0.9146 bits`, `dz = +1.128`, Holm `p = 9.9998e-05`).
7. **Threats to Validity & Limitations**: Experimental `op_virtual_costs` and `512 + 64N + 4L + 24D` weights are controlled synthetic stress parameters (`EXPERIMENTAL`/`ASSUMED`), not measured Dabao instruction CPI; physical Dabao board execution, TRNG noise quality, BIO jitter, and physical ReRAM retention remain unverified pending signing authorization.
8. **Future Work**: Authorized Xous `dabao` detached-app or signed evaluation deployment, hardware `TRNG`-seeded autonomous logging loops, and PicoRV32 `BIO` external sensor-modulated resource dynamics.
