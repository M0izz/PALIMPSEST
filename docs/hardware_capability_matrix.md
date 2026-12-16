# PALIMPSEST — Phase III: Hardware Portability, Capability Matrix & Security Authorization

- **Target SoC / Board**: Baochip-1x (`bao1x`) on Dabao evaluation board (rev `A0`), connected on `COM6` (`VID 0x1D50`, `PID 0x6196`, `bootwait=1`, `DEVELOPER_MODE == 0`).
- **Evidence Discipline**: Every item below explicitly distinguishes *Officially documented*, *Source-inspected*, *Emulator-modeled* (`BaochipRig`), *Compiled but unexecuted*, *Physically verified*, and *Unknown / unsupported*. Zero items claim physical silicon execution.

---

## 1. Hardware Security Boundary & Authorized Execution Investigation

| Investigation Item | Verified Finding | Source / Reference |
| --- | --- | --- |
| **Current Board Configuration** | Revision `A0`, `bootwait=1`, factory Xous/beta image intact, `DEVELOPER_MODE == 0`, signature check mandatory (`boot1`). | Previously inspected read-only `COM6` ID + `dabao-sdk/tools/sign_and_uf2.py` |
| **Developer-Key Signing Path** | `sign_and_uf2.py` embeds `DEV_KEY_B64` (`"KindlyNoteThisIsADevKeyDontUseForProduction"`, slot tag `dev `). Booting a dev-signed bare-metal UF2 causes `boot1` to enter developer mode and trigger irreversible device-secret wipe / one-way anti-rollback/developer counter transition. | `dabao-sdk/tools/sign_and_uf2.py#L69-L79`, Xous `bao1x` policy |
| **Detached App Workflow (`xous-core`)** | Official Xous `dabao` target builds `loader.uf2`, `xous.uf2`, and userland `apps.uf2` (`cargo xtask dabao <app>`). Detached userland apps run under Xous microkernel memory isolation and accept detached-app signatures without replacing `boot0`/`boot1`. | `betrusted-io/xous-core` (`bao1x` `dabao` target docs) |
| **Non-Developer Signing Availability** | Private signing keys for `beta`, `bao1`, or `bao2` slots are NOT present in `dabao-sdk` or local environment. Neither bare-metal UF2 images nor unauthorized detached apps can run on the factory-locked `DEVELOPER_MODE == 0` trust chain without either an authorized maintainer signature or user approval to transition a board to developer mode. | `dabao-sdk/tools/sign_and_uf2.py` |
| **Physical Execution Status** | **BLOCKED BY AUTHORIZATION** (not an engineering failure). C99 runtime builds cleanly for `rv32imac_zicsr_zifencei` and executes cleanly in `BaochipRig`. | Master Programme Security Boundary |

### Concise Technical Request Draft for Baochip Maintainers *(Not Sent — Held Pending User Approval)*

> **Subject**: Signed Evaluation / Detached-App Deployment Request for PALIMPSEST on Factory-Locked Dabao (A0)
>
> **Body**: We are developing PALIMPSEST, a freestanding RV32 C99 (`ilp32`, no libc heap, no dynamic allocation) artificial-ecosystem runtime tested cleanly in `BaochipRig`. Our Dabao rev A0 unit currently has factory firmware with `DEVELOPER_MODE == 0` and `bootwait` enabled. To preserve existing factory device secrets and security state while evaluating on silicon, we have no private key for the `beta`/`bao1`/`bao2` slots and cannot flash `DEV_KEY`-signed bare-metal UF2s. Could maintainers advise whether (a) an authorized `beta`/detached-app signing service exists for Xous `dabao` userland containers or signed evaluation binaries, or (b) an official factory-security-preserving deployment workflow exists for running our open-source RV32 binary without entering developer mode?

---

## 2. Real Memory Map & Application Budget Audit

Audited against `dabao-sdk/bao1x.ld`, `dabao-sdk/bao1x_mmu.ld`, `dabao-sdk/src/bao1x/hardware_rram/include/hardware/rram.h`, and `dabao-sdk/src/bao1x/hardware_regs/include/hardware/regs/addressmap.h`.

### 2.1 Baochip-1x Physical Memory Regions

| Region | Address Range | Size | Rules / Hardware Constraints |
| --- | --- | ---: | --- |
| `boot0` (ReRAM) | `0x60000000`–`0x6001FFFF` | `128 KiB` | Immutable, write-locked; brick hazard on write |
| `boot1` (ReRAM) | `0x60020000`–`0x6005FFFF` | `256 KiB` | Signed bootloader + USB/serial/PROG recovery; never write |
| **SIGBLOCK + Program** (ReRAM) | `0x60060000`–`0x6015FFFF` | `1,024 KiB` | `768 B` Ed25519ph sigblock (`0x60060000..0x60060300`), entry stub `0x60060300`, `_start` `0x60060400`; code cap `1,047,296 B` |
| **Runtime Storage** (ReRAM) | `0x60160000`–`0x603D9FFF` | `2,596,864 B` (~`2.48 MiB`) | Readable as memory (after cache flush), writable via `rram_write()` in `32 B` aligned pages |
| Security Counters & Data Slots | `0x603DA000`–`0x603FFFFF` | `152 KiB` | One-way counters (`0x603DA000`) & keys (`0x603E0000`); never touch |
| **SRAM (Bare-Metal `bao1x.ld`)** | `0x61000000`–`0x611FFFFF` | `2,097,152 B` (`2 MiB`) | `.data` + `.bss`, `_sevs_crash_start` (`256 B`), `_stack_size = 8 KiB` (`0x2000`), `_trap_stack_size = 2 KiB` (`0x800`) |
| **SRAM_S (MMU Mode `bao1x_mmu.ld`)** | `0x61021000`–`0x611FFFFF` | `1,961,984 B` (~`1.87 MiB`) | Reserves `16 KiB` M-data, `16 KiB` M-stack, `80 KiB` page tables, `4 KiB` guard, **`8 KiB` S-main stack**, `4 KiB` guard, `4 KiB` S-trap stack |
| `IFRAM0` (DMA) | `0x50000000`–`0x5001EFFF` | `124 KiB` usable | Top `4 KiB` (`0x5001F000`) reserved for boot-chain UART TX buffer |
| `IFRAM1` (DMA) | `0x50020000`–`0x5003FFFF` | `128 KiB` | DMA buffers |

### 2.2 PALIMPSEST Memory Budget vs Real Dabao Limits

*(Using `test_sim.elf` / core `.o` measurements from `xpack-riscv-none-elf-gcc 15.2.0` `-Os`)*:

| Component | Target Region | Budgeted / Measured Size | Share / Headroom Notes |
| --- | --- | ---: | --- |
| Ecosystem Core Code (`pal_*.o` `.text` + HAL/drivers) | `RRAM` program (`1,047,296 B`) | ~`20–45 KiB` (`m214_batch.elf .text = 33,232 B`) | `< 4.3%` of `1,047,296 B` program window |
| Active Runtime State (`pal_sim_t`) | `SRAM` / `SRAM_S` (`.bss`) | **`136,576 B`** (`133.4 KiB`) | `6.51%` of bare-metal SRAM; `6.96%` of `SRAM_S` (`bao1x_mmu.ld`) |
| ↳ Environment (`pal_environment_t`) | inside `pal_sim_t` | `14,392 B` | `10x10` cells (`56 B`/cell) |
| ↳ Lineage Archive (`2048` nodes) | inside `pal_sim_t` | `90,120 B` | `44 B`/node (`pal_lineage_node_t`) |
| ↳ Organisms (`64`) + Genomes (`64`) + Arenas | inside `pal_sim_t` | `13,824 B` + metadata | `84 B`/org + `130 B`/genome |
| Optional Observer / Checkpoint Staging Buffer | `SRAM` / `SRAM_S` | `~4–16 KiB` (page-buffered) or `pal_sim_t` streaming | Streaming `32 B`-aligned avoids full double `pal_sim_t` copy unless dual-snapshot RAM desired |
| Telemetry History Buffer (optional, 1 tick) | `SRAM` / `SRAM_S` | `712 B` per `pal_tick_metrics_t` | Standalone device only needs 1 live `pal_tick_metrics_t` (`712 B`), NOT 120 ticks (`85,440 B`) |
| Call Stack (`pal_sim_run` max `-Os` path) | `_main_stack` (`8,192 B` default) | **`5,472 B`** static chain | Fits `8,192 B` (`bao1x.ld` & guarded `bao1x_mmu.ld`) with **`2,720 B` (`33.2%`) headroom** if caller `main()` < `2.5 KiB`! |
| Dual-Slot Crash-Safe Checkpoints (ReRAM) | `RRAM_USER_BASE` (`2,596,864 B`) | e.g. `2 x 160 KiB` = `320 KiB` | `12.3%` of `2.48 MiB` user ReRAM |
| **Total SRAM Headroom (`bao1x_mmu.ld`)** | `SRAM_S` (`1,961,984 B`) | **`~140–160 KiB` total** | **`~1.72 MiB` (> `89%`) free headroom** |

> [!WARNING]
> **Critical Stack Finding for Hardware Targets**: Both `dabao-sdk/bao1x.ld#L81` and `dabao-sdk/bao1x_mmu.ld#L24-L57` cap `_stack_size` at **`0x2000` (`8,192 B`)**, and `bao1x_mmu.ld` places an **unmapped 4 KiB guard page directly under it** (exceeding `8,192 B` causes an immediate store page fault). Production `pal_sim_run` peak static stack is **`5,472 B`**, which fits under `8,192 B`, whereas `test_sim.elf` (`run_unit_tests` + `pal_sim_run` = `9,632 B`) only passed on `link_emu.ld` because `_stack_size = 0x4000` (`16 KiB`). Production hardware firmware must keep caller stack frames small (e.g. `< 1 KiB`) or move `pal_repro_attempt` / `pal_mutate_genome` working buffers into `pal_sim_t` / static scratch if further margin is needed.

---

## 3. CPU, Execution & ABI Compatibility Audit

- **ISA & ABI**: `-march=rv32imac_zicsr_zifencei -mabi=ilp32` (`350 MHz` VexRiscv core, hardware multiply/divide + atomics + compressed insns, custom VexRiscv IRQ CSRs `0xBC0`/`0xFC0` or `BAO_MMU` supervisor `0x9C0`/`0xDC0`). No hardware FPU (`F`/`D`) — floating-point is avoided in `pal_sim_step`, and optional `pal_metrics_summarize_*` uses libgcc soft-float cleanly outside the tick critical path.
- **Timers & Timebase (`hardware/timer.h`, `ticktimer.c`, `wdt.c`, `rtc.c`)**:
  - `TICKTIMER` (`0xE001B000`): 64-bit millisecond counter (`millis()`, clocked from `ACLK = 350 MHz`).
  - `TIMER0` (`0xE001C000`): programmable down-counter with IRQ `30`.
  - `WDT` (`0x40041000`): ARM PrimeCell SP805 on `PCLK = 43.75 MHz`, max feed deadline `98,000 ms`, reset on `2 x timeout_ms`. Long autonomous ecosystem loops must feed `wdt_feed()` cleanly per tick or checkpoint cycle.
  - `RTC` (`0x40061000`): uncalibrated internal RC (`~23,970 Hz`, no external 32 kHz crystal on Dabao).
- **Critical ReRAM Execution Rule**: Interrupts (`mstatus.MIE` via `critical_enter()`/`critical_exit()`, or `ecall` in `BAO_MMU`) MUST stay disabled during `rram_write_page()` staging + commit because interrupt handlers fetch from ReRAM and redirect RRC's last-touched-address latch. `RRC_CR` MUST NEVER be read (write-only `0xFC00` / `0xFC02`; reading triggers tamper counter).

---

## 4. Peripheral & Subsystem Capability Matrix

| Capability | Register / Header | Classification | Verified Evidence & PALIMPSEST Notes |
| --- | --- | --- | --- |
| **CPU (`RV32IMAC`)** | `bao/platform.h`, `-march=rv32imac_zicsr_zifencei` | **Officially documented / Source-inspected / Emulator-modeled / Compiled** | Verified across `252M+` insns in `BaochipRig`. Emulator does not model cache latency or exact silicon CPI. |
| **Custom CSRs (`0xBC0`/`0xFC0`)** | `hardware/timer.h` | **Officially documented / Source-inspected / Emulator-modeled** | Emulated in `BaochipRig._emulate_csr`; `0x9C0`/`0xDC0` supervisor aliases documented for `BAO_MMU`. |
| **SRAM (`2 MiB`)** | `bao1x.ld`, `bao1x_mmu.ld` | **Officially documented / Source-inspected / Emulator-modeled** | `2 MiB` total (`1.87 MiB` supervisor in MMU mode); `8 KiB` default stack constraint identified. |
| **ReRAM Storage (`~2.48 MiB`)** | `hardware/rram.h`, `rram.c` | **Officially documented / Source-inspected / Emulator-modeled (write rules)** | `32 B` page writes via `4x64b` stores + `RRC_CR` `0xFC02` + `0x5200`/`0x9528`; cache flush `fence.i` + `.word 0x500F`; `BaochipRig` enforces page rules, not physical power-loss retention or wear. |
| **Timers (`TickTimer`, `Timer0`)** | `hardware/timer.h`, `ticktimer.c` | **Officially documented / Source-inspected / Emulator-modeled (partial)** | `BaochipRig` synthesizes `TICKTIMER` from `insns // 350000`, `0` interrupt timer pacing fidelity. |
| **Watchdog (`WDT`)** | `hardware/wdt.h`, `wdt.c` | **Officially documented / Source-inspected / Emulator-watched (warning)** | PrimeCell SP805 on `43.75 MHz` PCLK (`max 98s`); `BaochipRig` logs access warnings without simulating reset escalation. |
| **RTC** | `hardware/rtc.h`, `rtc.c` | **Officially documented / Source-inspected / Emulator-watched (warning)** | Driven by uncalibrated RC (`~23,970 Hz`), unsuitable for wall-clock timing without calibration. |
| **TRNG (`SCE_TRNG`)** | `hardware/trng.h`, `trng.c` (`0x4002E000`) | **Officially documented / Source-inspected / Unsupported in `BaochipRig`** | Uses `FIFO5` + `RNG_BUF_B`, max `256` words/call, `1000 ms` timeout; `trng_generate` checked return required. Not emulated cleanly in `BaochipRig`. |
| **USB CDC (`Corigine UDC`)** | `examples/usb_cdc/main.c` (`tusb`) | **Officially documented / Source-inspected / Compiled (`usb_cdc.uf2`) / Unsupported in `BaochipRig`** | Polled main-loop TinyUSB CDC; overrides `boot1` USB while running (requires `RESET` for `boot1`). `BaochipRig` has no USB device emulation. |
| **UART (`UDMA UART2`)** | `hardware/uart.h`, `0x50103000` | **Officially documented / Source-inspected / Emulator-modeled (TX)** | `PB14`/`PB13` at `115200 8N1` requires DMA buffers in `IFRAM0`/`IFRAM1`; requires external USB-UART adapter unless USB CDC is used. |
| **BIO (`4x PicoRV32`)** | `hardware/bio.h`, `bio.c` (`0x50124000`) | **Officially documented / Source-inspected / Unsupported in `BaochipRig`** | Four `RV32-EMC` cores (`4 KiB` IMEM each) with TX/RX FIFOs; `FILTER_BASE/BOUNDS` write-only silicon bug; no coprocessor execution in `BaochipRig`. |
| **Signature / Crypto (`SCE`)** | `hardware/sign.h`, `aes.h`, `sha.h` | **Officially documented / Source-inspected / Emulator-modeled (`sce_model.py`)** | `ed25519_verify` / `sha` / `aes` share SCE RAM (`pke` clears AES key!). |
| **Physical Board Execution (`COM6`)** | Dabao rev A0 | **BLOCKED BY AUTHORIZATION** | All columns remain **NOT physically verified**. |
