# PALIMPSEST

> *"An artificial ecology shaped by the silicon it inhabits."*

**Milestone 1.2: Software Reference Engine + Controlled Substrate-Pressure Experiments**

PALIMPSEST investigates whether a heterogeneous, resource-constrained embedded computing substrate (the Baochip-1x RISC-V SoC on the Dabao board) can act as an active evolutionary environment in which hardware constraints shape which digital organisms survive, reproduce, and evolve.

This Milestone 1.2 release extends the **pure-Python software reference engine** (`SOFTWARE_REFERENCE` control plus `DABAO_A0_MODEL` profile) with explicit modeled memory accounting (`MemoryBudgetConfig`, `MemoryAccountant`) and configurable asymmetric virtual execution cost profiles (`ExecutionCostProfile`). It performs **zero hardware access**, **zero ReRAM writes**, and makes **no claim** of biological realism or measured silicon performance.

---

## Setup

- **Python**: `>= 3.12` (tested on `Python 3.14.3`)
- **Runtime dependencies**: Python standard library only (zero third-party runtime packages)
- **Dev/test dependency**: `pytest >= 8.0`

Run tests from `C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest` (or anywhere with `-c`):

```powershell
python -m pytest -c "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\pyproject.toml" "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\tests" -v
```

Run the deterministic baseline experiment:

```powershell
python "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\experiments\run_baseline.py"
```

This writes a generated report to [baseline_report.md](experiments/reports/baseline_report.md).

Run the Milestone 1.2 / 1.2.2 30-seed paired substrate-pressure experiments (A–E) and statistical validation:

```powershell
python "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\experiments\run_m12_experiments.py"
python "C:\Users\Moiz\Desktop\PALIMPSEST\palimpsest\experiments\run_m122_validation.py"
```

This writes machine-readable results to [m12_results.json](experiments/reports/m12_results.json), statistical validation to [m122_validation.json](experiments/reports/m122_validation.json), and the comparative report to [m12_report.md](experiments/reports/m12_report.md).

---

## Project Layout

```text
palimpsest/
  README.md
  pyproject.toml
  src/palimpsest/
    __init__.py
    instruction_set.py   # Bounded integer Opcode enum, InstructionSpec costs, operand validation
    genome.py            # Immutable validated Genome + default_forager_genome()
    organism.py          # Organism metabolic, spatial, lineage, and mutation state
    prng.py              # Deterministic MT19937 & PAL_PRNG_PCG32_V1 backends
    environment.py       # Bounded 2D grid, finite replenishable resources, cell/global caps
    mutation.py          # Seeded substitution, insertion, deletion + self-mutation
    reproduction.py      # Asexual inheritance, energy/age/capacity gates, failure tracking
    interpreter.py       # Bounded deterministic VM (no eval/exec)
    lineage.py           # Parent-child genealogy forest and lineage depth queries
    metrics.py           # Ecological, genetic, memory, virtual cost, and wall-time metrics
    simulation.py        # Seeded Simulation loop and SimulationSummary
    substrate.py         # M1.2 MemoryAccountant & ExecutionCostProfile models
    hardware/
      __init__.py
      profiles.py        # SOFTWARE_REFERENCE & DABAO_A0_MODEL with strict provenance
  tests/                 # Automated unit & integration test suite
  experiments/
    run_baseline.py      # Deterministic M1.1 MT19937 baseline runner
    run_pcg32_baseline.py # M2.0.2 PAL_PRNG_PCG32_V1 baseline runner
    run_m12_experiments.py # M1.2/M1.2.2 30-seed paired experiments (A-E)
    run_m122_validation.py # M1.2.2 paired statistics, CIs, MC perm, and checks
    reports/
      baseline_report.md
      m12_results.json
      m122_validation.json
      m12_report.md
  docs/
    architecture.md
    hardware_assumptions.md
    substrate_experiments.md
    m2_c_runtime_architecture.md
    m2_semantic_contract.md
    m2_prng_conformance.md
    m2_memory_layout.md
    m2_conformance_plan.md
    m2_mutation_conformance.md
  c_runtime/             # Portable C99 foundation, state, and mutation modules + RV32 emulator runners
```

---

## Architecture & Instruction Set

Each organism executes an immutable `Genome` of `Instruction(opcode, operand)` pairs inside a bounded VM (`Interpreter`):

| Opcode | Operand Range | Energy Cost | Virtual Cost | Semantics |
| --- | --- | ---: | ---: | --- |
| `NOOP` (0) | `0` | `1` | `1` | No-op; advances PC. |
| `SENSE` (1) | `0..3` | `1` | `2` | Write local resources (`0`), occupants (`1`), best neighbor dir (`2`), or energy (`3`) to `r_sense`. |
| `MOVE` (2) | `0..4` | `2` | `3` | Move 1 cell (`0=N, 1=E, 2=S, 3=W, 4=r_sense`), respecting grid bounds and `cell_capacity`. |
| `GATHER` (3) | `0..16` | `1` | `2` | Harvest up to `operand` (`0` = env limit) resources into cargo. |
| `METABOLIZE` (4) | `0..16` | `1` | `2` | Convert up to `operand` (`0` = all) cargo into usable energy (capped by `max_energy`). |
| `REPRODUCE` (5) | `0..1` | `1` (+repro cost) | `5` | Attempt asexual reproduction (`0` = same cell first, `1` = adjacent first). |
| `MUTATE` (6) | `0..2` | `2` | `4` | Modify own inherited genome (`0` = random sub, `1` = operand tweak, `2` = next slot sub). |
| `SKIP_IF` (7) | `0..3` | `1` | `1` | Skip next instruction if `r_sense==0` (`0`), `r_sense>0` (`1`), cargo==0 (`2`), or `energy>=repro_threshold` (`3`). |
| `WAIT` (8) | `0..4` | `0` | `1` | Yield remaining execution budget for the current tick and advance PC. |
| `HALT` (9) | `0..1` | `0` | `1` | `0` = stop current tick and reset `PC=0`; `1` = permanently halt execution. |

For design rationale, C-portability rules, and M1.2 experimental provenance, see [docs/architecture.md](docs/architecture.md), [docs/hardware_assumptions.md](docs/hardware_assumptions.md), and [docs/substrate_experiments.md](docs/substrate_experiments.md).

---

## Known Limitations (Milestone 1.2)

1. **Software-only execution**: Runs in Python on the host CPU; no Dabao firmware, TRNG, BIO, or ReRAM operations are executed.
2. **Provisional Dabao numbers**: `DABAO_A0_MODEL` separates SDK-documented facts (`DOCUMENTED`) from provisional sizing choices (`ASSUMED`) and leaves unmeasured cycle/timing/power/endurance values explicitly `UNKNOWN` (`None`).
3. **Asexual reproduction & linear control flow**: Forward conditional skips + PC wrap only (no arbitrary backward jump labels, no inter-organism messaging, no sexual recombination yet).
4. **Virtual cost != silicon cycles**: `total_virtual_execution_cost` is an abstract VM metric, distinct from host `measured_wall_time_ms` and future Baochip-1x `mcycle` counts.
