# PALIMPSEST

> *"An artificial ecology shaped by the silicon it inhabits."*

PALIMPSEST investigates whether heterogeneous, resource-constrained embedded computing substrates can act as active evolutionary environments where memory budgets, asymmetric instruction costs, and non-volatile persistence shape which digital organisms survive, reproduce, and evolve.

---

## Status Classification (Strict Evidence Boundaries)

| Category | Components / Artifacts |
| --- | --- |
| **Completed (Python Host Reference)** | Full Python evolution VM (`src/palimpsest/`), deterministic `MT19937` & `PAL_PRNG_PCG32_V1`, `57` passing pytest checks (`tests/`), `M1.1`/`M1.2`/`M1.2.2` reproducible baselines & statistics (`experiments/reports/`). |
| **Emulator-Verified (`BaochipRig` RV32)** | Standalone ISO C99 RV32 runtime (`c_runtime/`, zero heap / zero libc / zero libm in core loop): Foundation (`140/140`), State (`35/35`), Mutation (`29/29`), Interpreter (`36/36`), Reproduction (`23/23` + `10/10` fixtures), Full Simulation (`29/29` + `8/8` multi-tick scenarios), and Platform HAL / 32B ReRAM Fault-Injection / Entropy / Observer tests (`test_platform.elf`), plus `M2.1.4` 30-seed cross-language conformance campaign (`c_runtime/run_m214_experiments_emu.py`). |
| **Compiled, Not Executed on Silicon** | `test_*.elf`, `m214_batch.elf`, `test_platform.elf` (`xpack-riscv-none-elf-gcc 15.2.0`, `-march=rv32imac_zicsr_zifencei -mabi=ilp32 -Os`), and `dabao-sdk/build/blink.uf2` / `usb_cdc.uf2`. |
| **Designed (Hardware-Ready Spec)** | Baochip-1x portability & 8 KiB stack audit ([hardware_capability_matrix.md](docs/hardware_capability_matrix.md)), 4-layer HAL ([hardware_runtime_architecture.md](docs/hardware_runtime_architecture.md)), dual-slot 32B ReRAM crash recovery ([reram_persistence_design.md](docs/reram_persistence_design.md)), TRNG seeding governance ([trng_integration_design.md](docs/trng_integration_design.md)), PicoRV32 BIO feasibility ([bio_integration_feasibility.md](docs/bio_integration_feasibility.md)), autonomous observer protocol ([observer_architecture.md](docs/observer_architecture.md)). |
| **Planned** | Companion UI visualization implementation (`Living World`, `Evolution Tree`, `Genetic Laboratory`, `Memory Archive`, `Resurrection`), live device transport binding pending signing authorization, and publication experiments ([experimental_methodology.md](docs/experimental_methodology.md)). |
| **Physically Verified** | **None.** Read-only USB serial identification only (`COM6`, `VID 0x1D50`, `PID 0x6196`, `bootwait=1`, `DEVELOPER_MODE == 0`). Physical board execution is **BLOCKED BY AUTHORIZATION** pending factory-security-preserving signing or detached-app deployment. |

---

## Architecture Diagram

```text
+----------------------- Python Reference (`src/palimpsest/`) -----------------------+
| Simulation <-> Environment <-> Interpreter (10 Opcodes) <-> Lineage / MemoryAccountant |
+-----------------------------------------||-------------------------------------------+
                              PAL_PRNG_PCG32_V1 Differential Parity
                                          ||
+--------------------------- C99 RV32 Runtime (`c_runtime/`) ---------------------------+
| Core Loop (`pal_sim_step`, zero-heap, zero-libm) + Optional `pal_metrics_summary`    |
| HAL Services: `pal_hal` | `pal_checkpoint` (Dual-Slot 32B NV) | `pal_entropy` | `pal_observer` |
+--------------------------------------------------------------------------------------+
            | Verified via `BaochipRig` (Unicorn RV32 emulator)         | Physical Silicon: BLOCKED
```

---

## Setup, Build, Test & Emulator Reproduction

### 1. Python Reference & Unit Tests
- Requires **Python >= 3.12** (verified on `Python 3.14.3`) and `pytest >= 8.0`. Runtime has zero external dependencies.

```powershell
# Run full Python regression suite
python -m pytest tests -v

# Historical MT19937 and PCG32 baselines
python experiments\run_baseline.py
python experiments\run_pcg32_baseline.py

# End-to-end Python + RV32 emulator demo (see docs/demo_walkthrough.md)
python experiments\run_demo.py
```

### 2. RV32 C99 Build & `BaochipRig` Emulator Suites
- Requires sibling `dabao-sdk` repository (`xpack-riscv-none-elf-gcc-15.2.0-1` in `../dabao-sdk/`) and `.venv-emu` (`unicorn`, `pyelftools`).

```powershell
# Clean RV32 build (zero warnings with -Wall -Wextra -Werror -pedantic)
powershell -ExecutionPolicy Bypass -File c_runtime\build_rv32.ps1 -Clean

# Execute all RV32 conformance & hardware-readiness suites in BaochipRig
..\.venv-emu\Scripts\python.exe c_runtime\run_tests_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_state_conformance_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_mutation_conformance_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_interpreter_conformance_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_repro_conformance_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_sim_conformance_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_platform_emu.py
..\.venv-emu\Scripts\python.exe c_runtime\run_m214_experiments_emu.py
```

---

## Repository Index

- **Virtual Machine & Simulation (`src/palimpsest/`)**: `instruction_set.py`, `genome.py`, `organism.py`, `prng.py`, `environment.py`, `mutation.py`, `reproduction.py`, `interpreter.py`, `lineage.py`, `metrics.py`, `simulation.py`, `substrate.py`, `hardware/profiles.py`.
- **Portable C99 Runtime (`c_runtime/`)**:
  - Core headers & sources (`include/palimpsest/`, `src/`): `pal_limits.h`, `pal_types.h`, `pal_prng`, `pal_isa`, `pal_genome`, `pal_memory`, `pal_env`, `pal_organism`, `pal_lineage`, `pal_mutate`, `pal_repro`, `pal_interp`, `pal_metrics`, `pal_metrics_summary`, `pal_simulation`.
  - Hardware-readiness modules: `pal_hal`, `pal_entropy`, `pal_checkpoint`, `pal_observer`.
  - Tests & RV32 runners: `tests/`, `run_*_emu.py`, `build_rv32.ps1`, `platform/rv32_emu/`.
- **Research & Engineering Docs (`docs/`)**: See [MASTER_COMPLETION_TRACKER.md](docs/MASTER_COMPLETION_TRACKER.md), [m2_1_3_release_audit.md](docs/m2_1_3_release_audit.md), [hardware_capability_matrix.md](docs/hardware_capability_matrix.md), [hardware_runtime_architecture.md](docs/hardware_runtime_architecture.md), [reram_persistence_design.md](docs/reram_persistence_design.md), [trng_integration_design.md](docs/trng_integration_design.md), [bio_integration_feasibility.md](docs/bio_integration_feasibility.md), [observer_architecture.md](docs/observer_architecture.md), [experimental_methodology.md](docs/experimental_methodology.md), and [demo_walkthrough.md](docs/demo_walkthrough.md).

---

## Third-Party Attribution & Hardware Boundary

- Uses **xPack GNU RISC-V Embedded GCC (`15.2.0-1`)** for offline RV32 compilation, **Armstrong Subero / Baochip `dabao-sdk`** (Apache-2.0 drivers/headers + `BaochipRig` Unicorn emulator harness in sibling workspace), **Unicorn Engine**, and **pyelftools** inside `.venv-emu`.
- **License**: Licensed under the **Apache License, Version 2.0** — see [LICENSE](LICENSE).
- **Safety Notice**: Physical Dabao hardware (`COM6`) has NOT been flashed or modified. Never use `BaochipRig` emulation results as proof of physical silicon timing, TRNG entropy quality, BIO coprocessor behavior, or physical ReRAM retention.
