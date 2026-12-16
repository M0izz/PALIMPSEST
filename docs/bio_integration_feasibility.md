# PALIMPSEST — Phase VII: BIO Subsystem Investigation & Feasibility

## 1. Audited Programming Model (`dabao-sdk/src/bao1x/hardware_bio/include/hardware/bio.h`, `dabao-sdk/src/bao1x/hardware_bio/bio.c`, `dabao-sdk/examples/bio_fifo/main.c`)

- **Architecture**: BIO (`BIO_BDMA_BASE = 0x50124000`) is a cluster of **four PicoRV32 (`RV32-EMC`) deterministic I/O coprocessor cores**, NOT general-purpose SMP CPU cores sharing cache-coherent SRAM with the host VexRiscv processor.
- **Per-Core Resources**:
  - Dedicated `4 KiB` instruction memory per core (`BIO_IMEM0..3_BASE = 0x50125000..0x50128000`, `1,024` 32-bit words).
  - Dedicated fractional quantum clock dividers (`SFR_QDIV0..3`, running up to `700 MHz` `FCLK_HZ` when fast clock divider enabled via CGU).
  - Bidirectional host/core FIFOs (`TXF0..3`, `RXF0..3`; physical capacity `9` words = `8` FIFO words + output register). Host writes to a full FIFO are **silently dropped**; host reads from an empty FIFO **return the last popped word** — requiring explicit `bio_fifo_level()` checks before read/write.
  - Event mask (`x27`) / wait register (`x30`) and `IOX_SFR_PIOSEL` GPIO alternate-function `AF1` muxing.
  - Hardware-documented gotcha: `BIO_SFR_FILTER_BASE_0..3` / `BIO_SFR_FILTER_BOUNDS_0..3` DMA filter windows are **write-only due to a silicon bug** (`dabao-sdk/src/bao1x/hardware_bio/include/hardware/bio.h#L125-L127`).
- **Emulator Gap**: `BaochipRig` has NO PicoRV32 BIO instruction execution model (`bio_fifo`, `bio_isa`, and `bio_div` require `baoemu` RTL/C++ co-simulation or physical silicon; neither physical silicon nor `baoemu.exe` is authorized/present in our test environment).

---

## 2. Potential PALIMPSEST Integration Roles

| Use Case | Mechanism via BIO | Host Interface | Feasibility Verdict |
| --- | --- | --- | --- |
| **External Signal / Environmental Pressure** | Dedicated PicoRV32 core samples external GPIO pulse frequency / duty cycle / edge burst counts (`PB` pins via `IOX`) over fixed windows and pushes 32-bit resource-flux scalars into `RXF0`. | Host polls `bio_fifo_level(0)` once per tick and modulates bounded cell replenishment rate (`>= 0`). | **HIGH** (ideal use of PicoRV32 cycle determinism without burdening VexRiscv). |
| **Deterministic Cycle-Paced Tick Stimulus** | Core 1 runs quantum-divided (`SFR_QDIV1`) periodic event ticks asserting `BIO` IRQ lines cleanly without jittering main VexRiscv execution. | Event status / IRQ mask or FIFO heartbeat token. | **MEDIUM–HIGH** (alternative to `TIMER0`). |
| **Executing PALIMPSEST Organisms Inside BIO** | Attempting to port `pal_interp_execute_tick` onto PicoRV32 `IMEM` (`4 KiB`) + FIFO state streaming. | Blocked by `4 KiB` IMEM cap, lack of shared organism arena access without DMA gutter overhead, and `bio_park` synchronization complexity. | **NOT RECOMMENDED** (host VexRiscv executes `pal_sim_step` cleanly in `~38 KiB` RRAM). |

---

## 3. Resource, Determinism & Concurrency Requirements

- **Reproducibility Boundary**: Any live physical input injected from BIO into `Environment` replenishment breaks pure `PAL_PRNG_PCG32_V1` seed replay unless every per-tick external scalar is recorded alongside the tick log / observer stream. Therefore, BIO-coupled ecosystems must be classified explicitly as **hardware-driven external-input runs**, distinct from closed-seed substrate baselines.
- **Physical Execution Status**: **DEFERRED / BLOCKED BY AUTHORIZATION** — no physical BIO execution or `COM6` access occurred in this programme.
