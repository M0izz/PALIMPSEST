# PALIMPSEST — Phase IV: Hardware-Ready Runtime Architecture

## 1. Architectural Separation (Four Layers)

```text
+-------------------------------------------------------------------+
| Layer 4: Application / Autonomous Runner / Observer Transport     |
|   pal_observer.h/.c  |  device_main loop  |  USB CDC / UART2      |
+-------------------------------------------------------------------+
| Layer 3: Services (Persistence & Entropy Governance)              |
|   pal_checkpoint.h/.c (dual-slot 32B ReRAM)                       |
|   pal_entropy.h/.c    (TRNG seed + health + mode enforcement)     |
+-------------------------------------------------------------------+
| Layer 2: Platform Hardware Abstraction Layer (pal_hal.h/.c)       |
|   Deterministic Test/Emulator Adapter  |  Future bao1x HAL impl   |
+-------------------------------------------------------------------+
| Layer 1: Portable PALIMPSEST Evolutionary Core (Zero HW Deps)     |
|   pal_prng, pal_isa, pal_genome, pal_memory, pal_env,             |
|   pal_organism, pal_lineage, pal_mutate, pal_repro,               |
|   pal_interp, pal_metrics, pal_simulation                         |
+-------------------------------------------------------------------+
```

- **Strict Independence Rule**: Layer 1 (`pal_sim_step`, `pal_interp`, `pal_repro`, `pal_mutate`, `pal_metrics`) has zero hardware register headers, zero libc/libm dependencies, zero dynamic allocation, and zero hidden global state.
- **Explicit Error Rule (No Silent Fake Hardware)**: Every HAL operation returns explicit `pal_status_t` (`PAL_OK`, `PAL_ERR_UNSUPPORTED`, `PAL_ERR_TIMEOUT`, `PAL_ERR_IO`, `PAL_ERR_CORRUPT`, `PAL_ERR_OUT_OF_BOUNDS`). Unimplemented HAL slots MUST fail closed with `PAL_ERR_UNSUPPORTED` rather than substituting fake entropy or volatile memory.

---

## 2. HAL Interface Contract ([pal_hal.h](../c_runtime/include/palimpsest/pal_hal.h))

| Subsystem | Function | Required Hardware / Host Semantics |
| --- | --- | --- |
| Lifecycle | `pal_hal_init`, `pal_hal_deinit` | Initialize clocks/driver state before any peripheral call. |
| Monotonic Time | `pal_hal_millis` | `dabao-sdk` `millis()` (`TICKTIMER`, 64-bit `ACLK`-derived ms); emulator/test context monotonic counter. |
| Watchdog | `pal_hal_wdt_feed` | Feeds PrimeCell SP805 (`wdt_feed()`, max deadline `98s`); autonomous loops feed per tick and before long checkpoint commits. |
| Entropy | `pal_hal_get_entropy` | Checked hardware read (`trng_generate`, `<= 256` words, `1000 ms` timeout); rejects `trng_random()` silent error swallowing. |
| Persistence | `pal_hal_nv_read`, `pal_hal_nv_write_page` | Exact `PAL_HAL_NV_PAGE_SIZE = 32` byte writes (`rram_write_page` on `RRAM_USER_BASE`); rejects unaligned offsets (`PAL_ERR_INVALID_ARG`). |
| Memory Info | `pal_hal_mem_info` | Reports target SRAM total, static runtime footprint, reserved stack ceiling (`8,192 B`), NV capacity, and `32 B` page size. |
| Diagnostics | `pal_hal_diag_write` | Non-blocking or bounded TX to USB CDC (`tusb`) / `UART2` (`PB14`/`PB13`) / host capture buffer. |

---

## 3. Target Adapter Status

1. **Deterministic Host & `BaochipRig` Test Adapter** ([pal_hal.c](../c_runtime/src/pal_hal.c)): Implemented, compiled to RV32, and tested inside `BaochipRig` (`test_platform.elf`), including fault-injection support for unaligned NV offsets, partial-page write aborts, unavailable hardware, TRNG timeouts, and stuck-zero TRNG faults.
2. **Baochip-1x Bare-Metal Adapter**: Architecturally specified directly against audited `dabao-sdk` drivers (`rram.h`, `trng.h`, `timer.h`, `wdt.h`, `tusb` CDC / `uart.h`), held unlinked to physical silicon until an authorized signing/deployment path is available.
