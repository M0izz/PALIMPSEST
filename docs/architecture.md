# PALIMPSEST Milestone 1.1 Architecture

## Overview

`palimpsest` is a modular, deterministic artificial-ecology reference engine designed so its VM, organism state, and resource rules map cleanly to fixed-size C structs on the Baochip-1x (`dabao-sdk`) in later milestones.

## Module Responsibilities

- `src/palimpsest/instruction_set.py`: Fixed `Opcode` integer enum (`0..9`), `InstructionSpec` static table of operand bounds and deterministic costs, `Instruction` validation, and bounded random sampling. No `eval`/`exec` or arbitrary Python execution.
- `src/palimpsest/genome.py`: Immutable `Genome` sequence with length bounds (`[min_length, max_length]`), validation (`validate_genome`), and baseline founder genome (`default_forager_genome`).
- `src/palimpsest/organism.py`: `Organism` state record (ID, `parent_id`, `generation`, spatial coordinates, energy budget, age/lifespan, `pc`, `r_sense`, execution counts, reproduction counters, `mutation_history`).
- `src/palimpsest/environment.py`: Bounded 2D grid of `Cell`s holding finite replenishable resources and occupant lists capped by `cell_capacity` and global `max_population`.
- `src/palimpsest/mutation.py`: Seeded substitution, insertion, and deletion operators (`mutate_genome`) plus organism-initiated `apply_self_mutation` (`MUTATE`), all strictly clamped to `[min_length, max_length]`.
- `src/palimpsest/reproduction.py`: Asexual reproduction with energy threshold, energy deduction, minimum age gate, local/adjacent placement, and failure accounting.
- `src/palimpsest/interpreter.py`: Bounded step-by-step VM enforcing `max_instructions_per_tick`, basal metabolism, energy depletion death, lifespan death, operand checks, and PC progression.
- `src/palimpsest/lineage.py`: Parent-child genealogy forest (`LineageTracker`) tracking founder clades, ancestor chains, birth/death ticks, and max lineage depth.
- `src/palimpsest/metrics.py`: Per-tick and per-generation ecological/genetic metrics, separating `total_virtual_execution_cost` (abstract VM units) from `measured_wall_time_ms` (host `time.perf_counter()`).
- `src/palimpsest/simulation.py`: Deterministic tick loop (`Simulation`) shuffling turn order via seeded `random.Random` and collecting `SimulationSummary`.
- `src/palimpsest/hardware/profiles.py`: Provenance-checked `HardwareProfile` abstraction (`SOFTWARE_REFERENCE` and provisional `DABAO_A0_MODEL`).

## C-Portability Principles

1. **Fixed integer opcodes and scalar operands**: `Instruction(opcode: uint8, operand: int8)` maps directly to a compact C struct.
2. **Static bounds everywhere**: Fixed `max_organisms`, fixed `max_genome_length`, and bounded `max_instructions_per_tick` align with `dabao-sdk`'s heap-free static SRAM model.
3. **Deterministic RNG boundary**: All stochastic choices flow through an explicit `random.Random(seed)` instance, ready to be replaced by a seeded PRNG or hardware `trng_generate()` entropy stream later.
