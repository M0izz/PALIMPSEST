# PALIMPSEST Emulator Feasibility Assessment (M0.2)

This assessment evaluates whether the validated `dabao-sdk/tools/emu/baochip_emu.py` rig (`unicorn 2.1.4`, `pyelftools 0.33`) can host PALIMPSEST's future bare-metal C99 evolution engine and which behaviors must still await physical Dabao hardware qualification.

---

## 1. Can our future C99 PALIMPSEST VM execute in this emulator?

**Yes.** The C99 VM core (fixed-size `Instruction` structs, bounded interpreter loop, organism pool, 2D grid, deterministic PRNG, mutation/reproduction logic, lineage counters, and `mini_printf` UART2 telemetry) relies solely on standard `RV32IMAC` CPU execution, `.data`/`.bss` in SRAM, stack execution, and `UDMA UART2` TX DMA from `IFRAM0` — all of which are **implemented and tested** in `baochip_emu.py`.

## 2. Can it run without relying on unsupported hardware behavior?

**Yes, provided we enforce clean HAL separation:**
- **Seeded PRNG instead of `trng_generate()`**: `baochip_emu.py` does not emulate SCE TRNG (`FIFO5_COUNT()` stays `0`), so firmware must use an explicit deterministic PRNG (e.g., `xorshift32` / `pcg32`) seeded via build-time or host-injected parameters when running in the emulator, with a thin entropy-source interface that can later consume `trng_generate()` on physical hardware.
- **Software/CPU execution instead of BIO**: Do not depend on `bio_init()` / `bio_dma_*` in emulator runs (`bio_init()` fails its poll loop and `BIO_SFR_CFGINFO` reads `0`).
- **Avoid `delay_ms()` busy-waits**: At `350,000` instructions per emulated millisecond, even `delay_ms(10)` burns `3.5M` Unicorn instructions. Keep diagnostic emulator loops free of artificial millisecond sleeps.
- **Avoid `BAO_MMU=1` in `baochip_emu.py`**: `ecall` is fatal in `baochip_emu.py:406-407`; test bare-metal `bao1x.ld` images here. (Wait for `baoemu.exe` or hardware for `BAO_MMU` supervisor-mode testing.)

## 3. Can we test fixed-size SRAM structures?

**Yes.** `baochip_emu.py` maps the exact `2 MB` SRAM (`0x61000000`–`0x61200000`) and `124 KB` usable `IFRAM0` (`0x50000000`–`0x5001EFFF`) laid out by `bao1x.ld`, dirties initial SRAM (`0xCD`) before `crt0.S` runs to verify `.bss` initialization, enforces stack placement (`_main_stack_top`, `_trap_stack_top`), and rejects unmapped/out-of-bounds memory accesses via `_hook_unmapped`. We can validate static memory footprint (`riscv-none-elf-size`), pointer bounds, `.dma_buffers` placement in `IFRAM`, and deterministic state layout completely in the emulator.

## 4. Can we validate RRAM persistence safely in the emulator?

**Partially — protocol safety yes, hardware persistence only with a host harness:**
- **What `baochip_emu.py` validates well**: It verified all 5 `rram.elf` tests (`rram_write`, `rram_write_page`, `rram_erase_page`, unaligned RMW, readback verification) and strictly enforces the exact 32-byte single-page staging protocol, `RRC_CR` (`0xFC00`/`0xFC02` only), and fatal bounds protection against touching `boot0`/`boot1` (`< 0x60060000`), `RRC` reads (`0x40000000`), or security slots (`>= 0x603DA000`).
- **What it does NOT automatically do**: `BaochipRig` creates fresh memory on every Python instantiation, so persistence across simulated power cycles requires saving/reloading the `0x60160000`–`0x603D9FFF` RRAM byte range in a Python test harness around `BaochipRig`. Even then, that only tests software serialization/recovery logic — **not** physical ReRAM write latency, endurance, or A0 silicon electrical hazards.

## 5. Can we test deterministic evolution and restart recovery?

**Yes (functional equivalence & checkpoint recovery):**
- By running a compiled C99 PALIMPSEST ELF inside `BaochipRig` with a deterministic PRNG seed, we can verify bit-exact correspondence between the Python reference engine (M1.1) and the compiled RV32IMAC C99 engine over `UART2` telemetry and SRAM/RRAM inspection.
- By snapshotting `RRAM_USER_BASE` (`0x60160000+`) from one `BaochipRig` run and loading it into a fresh `BaochipRig` instance before `emu_start()`, we can validate RRAM checkpoint serialization, checksums, and warm-restart lineage recovery with zero risk of wearing or bricking the physical Dabao board.

## 6. Can we meaningfully test BIO-assisted execution?

**No.** `baochip_emu.py` does not emulate any of the four PicoRV32 BIO cores, IMEM execution, FIFOs, quantum clock dividers, or BIO DMA (`Core 3`). As observed in `bio_blink.elf`, `BIO_SFR_CFGINFO` and `BIO_SFR_DBG0` read `0`, causing `bio_init()` to fail silently if unchecked while `bio_core_trapped()` misleadingly returns `0`. BIO offloading and BIO DMA speedup **cannot** be evaluated in `baochip_emu.py`.

## 7. Which performance measurements would be invalid or misleading?

The following emulator metrics must **never** be reported as Dabao hardware measurements:
1. **Wall-clock execution speed**: Unicorn JIT speed on the host x86_64 PC has no relation to `350 MHz` VexRiscv execution speed.
2. **Instruction counts as cycle counts or timing**: `TICKTIMER` uses a hardcoded `350,000` instructions/ms (`1` insn = `1` `ACLK` cycle), ignoring pipeline stalls, cache misses, RRAM wait states, and peripheral bus latency.
3. **UART / RRAM / Crypto / BIO latency**: UART DMA completes in 1 instruction (`0` baud delay), RRAM page commits complete in `0` wait cycles, and SCE PKE/ALU run in Python in 1 instruction.
4. **Power consumption or thermal behavior**: Entirely absent from the emulator.

## 8. What must eventually be measured on physical hardware?

Only physical Baochip-1x silicon (or cycle-accurate RTL simulation, if available) can measure:
1. Actual `mcycle` / `millis()` cost per VM instruction and per ecological tick (`measured_organism_tick_cycles`).
2. Actual `trng_generate()` throughput (`measured_trng_words_per_sec`) and entropy quality.
3. Actual `rram_write_page()` latency (`measured_rram_page_write_us`), power sensitivity, and safe endurance bounds on `A0` silicon (`rram_endurance_cycles_verified`).
4. Actual `BIO` coprocessor & `bio_dma` speedup vs RV32 CPU (`measured_bio_speedup_factor`).
5. Actual `USB CDC` throughput and board power draw (`measured_power_mw`).

---

## Recommended Next Technical Experiment

Before touching the physical Dabao or writing the full C99 port, proceed cleanly in two ordered steps:

1. **M1.2 (Software-Only Substrate-Pressure Experiments in Python)**: Using the validated M1.1 Python engine (which has 38 passing tests), introduce configurable substrate-cost profiles (e.g., asymmetric instruction virtual/energy costs, tighter `max_organisms` / `max_genome_length` SRAM caps, and simulated entropy/storage budgets) to test PALIMPSEST's core research question in controlled reproducible runs.
2. **M2.0 (First C99 Emulator Smoke Test, Zero Hardware Risk)**: Once M1.2 experiments settle the VM cost/constraint model, compile a minimal C99 `palimpsest_vm` smoke ELF (`bao1x.ld`, deterministic `xorshift32` PRNG, `mini_printf` over `UART2`, static SRAM pool, zero `trng`/`bio`/`delay_ms` dependencies) and execute it inside `baochip_emu.py` to verify bit-for-bit parity with the Python M1.1/M1.2 engine before ever deciding on physical board deployment.
