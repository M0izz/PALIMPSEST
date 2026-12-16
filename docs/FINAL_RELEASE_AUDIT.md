# PALIMPSEST — Final Independent Release Gate Audit

- **Repository**: `palimpsest/`
- **Pushed Baseline**: `11fe04ae14fbb672e0112f8ff5e0fdd6f352eee2` (`main == origin/main` locally)
- **SDK Sibling**: `../dabao-sdk/` (`dabao-sdk`)
- **Audit Mode**: Read-only verification across code, tests, statistics, ELF sections, compiler stack reports, SDK hardware sources, and Git state (no commits, no pushes, no `COM6` / physical board access).

---

## 1. Classification Legend

- **VERIFIED**: Directly observed on host/Git/Python in this audit session.
- **VERIFIED IN EMULATOR ONLY**: Executed inside Unicorn `BaochipRig` RV32 emulator (`0` violations); NOT physical Dabao silicon.
- **SOURCE-INSPECTED**: Verified directly in local C/Python/linker/SDK source files.
- **PROVISIONAL**: Supported by static analysis or software/emulator model; relies on target-ABI, synthetic parameter, or unmeasured physical assumptions.
- **BLOCKED**: Requires external authorization / hardware access (`COM6`).
- **NOT TESTED**: Outside offline sandbox or test harness capability.

---

## 2. Final Verification Runs & Activity-Log Discrepancy Resolution

### Activity-Log Discrepancy Explained
During the previous closeout turn, `run_sim_conformance_emu.py` (`task-1905`) appeared as `RUNNING` at `02:40:38` in a status check and exited with code `0` at `02:45:44` (`252,358,627` RV32 insns, `0` violations, `29/29 PASSED`, `8/8` scenarios matched) before the previous summary was sent. To eliminate all ambiguity, **every test suite and conformance runner was re-executed cleanly in this gate session**:

| Check | Exact Command / Runner | Exit Code | Result Summary | Classification |
| --- | --- | ---: | --- | --- |
| Python regression suite | `python -m pytest tests -v` | `0` | **`57/57` PASSED** (`11.82s`, `0` skipped) | **VERIFIED** |
| Foundation RV32 | `c_runtime\run_tests_emu.py` | `0` | **`140/140` PASS**, PCG32 exact (`160,140` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| State & Init conformance | `c_runtime\run_state_conformance_emu.py` | `0` | **`35/35` PASS**, `4/4` fixtures (`16,688,290` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Mutation conformance | `c_runtime\run_mutation_conformance_emu.py` | `0` | **`29/29` PASS**, `16/16` fixtures (`160,989` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Interpreter conformance | `c_runtime\run_interpreter_conformance_emu.py` | `0` | **`36/36` PASS**, `16/16` fixtures (`429,918` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Reproduction conformance | `c_runtime\run_repro_conformance_emu.py` | `0` | **`23/23` PASS**, `10/10` fixtures (`2,611,530` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Simulation conformance | `c_runtime\run_sim_conformance_emu.py` | `0` | **`29/29` PASS**, `8/8` scenarios (`252,358,627` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Platform HAL / ReRAM / TRNG / Obs | `c_runtime\run_platform_emu.py` | `0` | **`94/94` PASS**, uninterrupted == resumed RNG (`45,084,412` insns, `0` viol) | **VERIFIED IN EMULATOR ONLY** |
| Reproducible demo | `python experiments\run_demo.py` | `0` | Python `A` vs `D` + RV32 platform ELF PASS | **VERIFIED IN EMULATOR ONLY** |
| M2.1.4 30-seed JSON verification | Python script over `m214_results.json` | `0` | All `5` conds x `30` seeds = `150` unique valid pairs; all aggs/paired stats <= `1e-12` | **VERIFIED** (+ RV32 logs: `8,762,178,709` insns) |
| Remote GitHub content check | `git ls-remote origin` | `0` | Verified live (`HEAD` & `refs/heads/main` == `11fe04ae14fbb672e0112f8ff5e0fdd6f352eee2`, outside sandbox) | **VERIFIED** |

*(Note: Prompt Section 2 refers to `experiments/experimental_methodology.md`; the actual file resides at [docs/experimental_methodology.md](experimental_methodology.md), matching all README links.)*

---

## 3. Independent M2.1.4 Statistical Audit

Inspected [m214_results.json](../experiments/reports/m214_results.json), [m214_report.md](../experiments/reports/m214_report.md), [run_m214_experiments_emu.py](../c_runtime/run_m214_experiments_emu.py), [m214_batch.c](../c_runtime/tests/m214_batch.c), and [experimental_methodology.md](experimental_methodology.md):

- **Design Integrity (`VERIFIED`)**: Exactly `30` matched seeds (`[20261215, 1001..1029]`), `5` conditions (`A..E`), `150` unique `(condition, seed)` runs, `0` missing/duplicate/failed runs (`status == 0`, `30/30` survival across all 5 conditions). Starting configs in `m214_batch.c` (`build_m12_base_cfg`) match Python `build_sim_config` (`mutation_rate=0.06` vs `60000` ppm Q0.32, `PRNG_PCG32_V1`), and every run asserted bit-exact C==Python state before statistical aggregation.
- **Recomputed Raw Stats (`VERIFIED`)**: All 5 condition aggregates (31 metrics each) and all 5 paired comparisons (13 metrics each) matched raw JSON within `<= 1e-12`:
  - `A`: `2.720298 +- 0.459612` (`med 2.723782`)
  - `B`: `2.883574 +- 0.427446` (`med 2.741004`), `B - A = +0.163276`, 95% CI `[-0.078908, +0.405459]`, `dz = +0.251744`, Holm `p = 0.342633`
  - `C`: `4.226624 +- 0.377873` (`med 4.207810`), `C - A = +1.506326`, 95% CI `[+1.258999, +1.753652]`, `dz = +2.274205`, Holm `p = 9.9998e-05`
  - `D`: `3.634914 +- 0.518363` (`med 3.653214`), `D - A = +0.914616`, 95% CI `[+0.611728, +1.217504]`, `dz = +1.127556`, Holm `p = 9.9998e-05`
  - `E`: `4.094934 +- 0.409758` (`med 4.093982`), `E - A = +1.374636`, 95% CI `[+1.155312, +1.593960]`, `dz = +2.340363`, Holm `p = 9.9998e-05`
  - `C - E`: `+0.131689`, 95% CI `[-0.061033, +0.324412]`, `dz = +0.255152`, Holm `p = 0.342633`
- **Permutation Pseudocount Precision (`VERIFIED` / Minor Formatting Note)**: `_paired_permutation_p` uses `50,000` sign-flip iterations with pseudocount `(exceedances + 1) / (50000 + 1)`, yielding `min_resolution = 1.999960000799984e-05` stored accurately in JSON (`C-A`, `D-A`, `E-A` = `1.99996e-5`), rounded cleanly by `:.5g` in markdown to `2e-05`, and Holm-adjusted (`x 5`) to `9.9998e-05`.
- **Historical Baselines (`VERIFIED`)**: `baseline_report.md`, `pcg32_baseline_report.md`, `m12_report.md`, `m12_results.json`, and `m122_validation.json` have zero diff against `11fe04a`.

---

## 4. Stack & Memory Safety Audit (`RV32 / ILP32`)

Fresh `-Os -fstack-usage` across all 17 core C99 modules + `riscv-none-elf-nm.exe` ELF `.bss` maps:

- **Static `.bss` Breakdown (`VERIFIED` on ELF artifacts)**:
  - `test_sim.elf` (`529,256 B`): `g_sim` (`136,576 B`) + `g_hist` (`85,440 B`) + `g_pal_sim_report` (`307,240 B`).
  - `m214_batch.elf` (`224,600 B`): `g_sim` (`136,576 B`) + `g_hist` (`85,440 B`) + `g_m214_report` (`2,576 B`) + `g_m214_seed` (`8 B`).
  - `test_platform.elf` (`673,856 B`): three `pal_sim_t` instances (`3 x 136,576 = 409,728 B`) + `g_nv_backing` (`262,144 B`) + telemetry test buffers (`1,984 B`).
- **Compiler Static Stack & Call Chains (`SOURCE-INSPECTED` / `PROVISIONAL` vs physical hardware)**:
  - **Deepest Simulation Path (`pal_sim_run`)**: `768` (`pal_sim_run`) + `1,152` (`pal_sim_step`) + `432` (`pal_interp_execute_tick`) + `128` (`sim_hook_repro`) + `1,424` (`pal_repro_attempt`) + `1,392` (`pal_mutate_genome`) + `80` (`do_substitute`) + `32` (`pal_mutate_random_instruction`) + `32` (`pal_prng_below`) + `32` (`pal_prng_below_checked`) = **`5,472 B`** (**`4,704 B`** if stepping via `pal_sim_step` directly).
  - **Persistence Paths (disjoint from `pal_sim_step`)**: `pal_checkpoint_save` (`272`) + `pal_checkpoint_probe.part.0` (`448`, sibling before streaming!) vs `stream_sim_payload` (`2,944`) + `pal_hal_nv_write_page` = **`~3,300 B`** max; `pal_checkpoint_recover` = **`3,024 B`** (+ leaf HAL `nv_read` / `pal_slot_arena_init`). Notice invoking checkpointing directly from a shallow `device_main()` loop alongside `pal_sim_step` (not nested inside `pal_sim_run` or heavy test frames) keeps BOTH execution (`4,704 B`) and persistence (`~3,300 B`) comfortably inside **`8,192 B`** (`0x2000`, `bao1x.ld` & guarded `bao1x_mmu.ld`, `2,720 B` margin under `pal_sim_run`).
  - **Trap/Callback Safety**: `bao1x.ld` (`0x800` = `2,048 B`) and `bao1x_mmu.ld` (`0x1000` = `4,096 B`) use a separate `_trap_stack_top`, isolating ISR stack usage from main stack. Emulator `test_sim.elf` exercised only `link_emu.ld`'s `16 KiB` stack (`run_unit_tests` + `pal_sim_run` = `9,632 B` static chain); physical SRAM/stack high-water marks are **NOT MEASURED** (**PROVISIONAL**).

---

## 5. ReRAM Checkpoint, TRNG & BIO Audit

- **ReRAM Persistence ([pal_checkpoint.h/.c](../c_runtime/src/pal_checkpoint.c), `dabao-sdk/src/bao1x/hardware_rram/rram.c`)**:
  - `VERIFIED IN EMULATOR ONLY` + `SOURCE-INSPECTED`: `128 KiB` dual slots (`256 KiB` vs `2,596,864 B` in `RRAM_USER_BASE`), `32 B` page alignment, IEEE CRC32 over header/payload/footer, 4-stage atomic commit-footer-last sequence, full validation prior to mutating `out_sim`, deterministic slot-level arena restoration (`pal_slot_arena_alloc` scans from slot `0`), and `4`-stage partial-page IO tear + bit-flip recovery with bit-exact resumed PCG32 parity.
  - `PROVISIONAL`: Payload structs (`pal_ckpt_fixed_body_t`, `pal_ckpt_living_entry_t`, `pal_lineage_node_t`, `pal_cell_t`) are serialized raw assuming **`RV32 / ILP32` little-endian** struct layout (not cross-architecture portable), and physical hardware power-loss / ReRAM endurance remain **BLOCKED / NOT TESTED** on silicon.
- **TRNG ([pal_entropy.h/.c](../c_runtime/src/pal_entropy.c), `dabao-sdk/src/bao1x/hardware_trng/trng.c`)**:
  - `SOURCE-INSPECTED` + `VERIFIED IN EMULATOR ONLY` *(mocked HAL)*: Correctly rejects silent `trng_random()` wrapping in favor of checked `trng_generate(buf, count <= 256)` (`-1` invalid, `-2` timeout). `PAL_ENTROPY_MODE_HARDWARE_SEEDED` fails closed on `PAL_ERR_UNSUPPORTED`, `PAL_ERR_TIMEOUT`, and stuck/repeating words (`PAL_ERR_IO`), with deterministic fallback permitted only under explicit `PAL_ENTROPY_MODE_AUTHORIZED_FALLBACK` (`used_authorized_fallback = 1`). Physical ring-oscillator entropy quality is **NOT TESTED** (`SCE_TRNG` absent in `BaochipRig`).
- **BIO (`dabao-sdk/src/bao1x/hardware_bio/include/hardware/bio.h`, `dabao-sdk/examples/bio_fifo/main.c`)**:
  - `SOURCE-INSPECTED`: Accurately characterizes the four `RV32-EMC` PicoRV32 cores (`4 KiB` IMEM each, 9-word FIFOs holding `8+1`, full-drop / empty-repeat behavior, `FILTER_BASE/BOUNDS` write-only silicon bug). Makes zero false execution claims; BIO integration remains **BLOCKED / DEFERRED**.

---

## 6. Security Boundary & Repository Release Hygiene

- **Security Status (`VERIFIED`)**: `COM6` was never opened, no bootloader/flash/reset/persistent/`--persistent` commands were invoked, factory firmware/keys/`DEVELOPER_MODE == 0` remain untouched, and no bypass was attempted. Physical execution remains **BLOCKED BY AUTHORIZATION**.
- **Git Hygiene (`VERIFIED`)**: The **`124`-file release manifest** (`85` tracked baseline files + `39` untracked release files: `4` root, `25` Python `src/`/`tests/`, `58` `c_runtime/`, `25` `docs/`, `12` `experiments/`) contains zero `.elf`/`.o`/`.uf2`/`.bin`/`.key`/`.pem`/`.venv`/toolchain artifacts (`58` `git status --short` entries: `19` modified including relative-link doc cleanups + `39` untracked new files including root `LICENSE`). `git diff --check` passed with zero whitespace/conflict errors; `git diff --cached --stat` is empty; `dabao-sdk` has zero modified tracked files.

---

## 7. Licensing & Public Release Check

- `dabao-sdk` is Apache-2.0 (`dabao-sdk/LICENSE`, with TinyUSB MIT and FatFS BSD-style third-party components); `xpack-riscv-none-elf-gcc` is GPLv3 + GCC Runtime Library Exception (build tool only).
- **Licensing Satisfied (`PALIMPSEST`)**: The canonical **Apache License, Version 2.0** file has been added at root ([LICENSE](../LICENSE), written independently without copying `dabao-sdk/LICENSE`), and [README.md](../README.md) now references root `LICENSE` cleanly. Workspace-specific `file:///` links across `docs/*.md` have also been replaced with valid repository-relative Markdown links (and inline-code `dabao-sdk/...` references for sibling SDK paths).

---

## 8. Final Release Gate Verdict

### **VERDICT: A — READY FOR PUBLIC RELEASE COMMIT & PUSH** *(Emulator-verified C99/RV32 + Python; physical `COM6` silicon deferred)*

- **Technical Code, Tests, Statistics & Hygiene**: **READY** — zero confirmed code defects, zero failing tests (`57/57` pytest, all `7` RV32 emulator suites passing after final `-Clean` rebuild, `150/150` M2.1.4 paired runs bit-exact across `8.76B` RV32 insns, `run_demo.py` passing, historical reports intact, security boundary clean).
- **Packaging & Origin Readiness**: **READY** — root Apache-2.0 [LICENSE](../LICENSE) added, relative Markdown links verified, `124`-file manifest reconciled cleanly, and `main` verified in sync with `origin/main` (`11fe04ae14fbb672e0112f8ff5e0fdd6f352eee2`). Physical Dabao (`COM6`) execution remains blocked/deferred by `DEVELOPER_MODE == 0` security policy and non-developer key unavailability.
