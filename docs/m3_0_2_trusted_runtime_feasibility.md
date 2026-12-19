# PALIMPSEST M3.0.2 — Trusted Runtime and Collateral Integration Feasibility

**Status:** Read-Only Architecture & Integration Feasibility Study (Physical Dabao A0 remained DISCONNECTED; no firmware built, signed, or flashed; zero source files modified)  
**Date:** 2026-12-19  
**Upstream Reference:** `betrusted-io/xous-core` `dev` branch (`19bdc467`)  
**Prerequisite Reference:** [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md)  
**PALIMPSEST C99 Baseline:** `palimpsest/c_runtime` (17 core ISO C99 modules, freestanding RV32 emulator verified)

Every substantive claim in this document carries an explicit evidence classification:
- **VERIFIED FROM SOURCE** — directly observed in `betrusted-io/xous-core` (`dev`, `19bdc467`) or `palimpsest/c_runtime` source files.
- **VERIFIED FROM DOCUMENTATION** — directly observed in `xous-core` documentation or accepted PALIMPSEST milestone documentation.
- **INFERRED** — derived strictly from verified source logic without compiling Xous firmware or running physical hardware.
- **UNKNOWN** — cannot be established from the inspected offline sources alone (e.g., due to partial-clone absence of host/kernel/std crates or unbuilt binary sizes).
- **REQUIRES PHYSICAL VALIDATION** — runtime, silicon, SRAM/stack, or RRAM persistence behavior that can only be established on physical Dabao hardware.

---

## Executive Summary

Integrating PALIMPSEST's freestanding ISO C99/RV32 evolution runtime into a **thin Rust Xous detached application** while delegating cryptographic sealing and protected persistence to **`services/keystore` (`PID 3`)** is **architecturally feasible (`INFERRED`) with zero changes required to the core C99 evolution logic (`VERIFIED FROM SOURCE`)**. However, **stock upstream `xous-core` (`19bdc467`) does NOT yet implement third-party collateral KDF or detached-app RRAM persistence out of the box (`VERIFIED FROM SOURCE`)**.

Three concrete upstream facts dictate the design:
1. **Zero C99 Porting Friction (`VERIFIED FROM SOURCE`):** All 17 core `.c` files and public headers in `c_runtime/` `#include` strictly `<stdint.h>`, `<stddef.h>`, and `<stdbool.h>` — zero heap allocation, zero `stdio`/`stdlib`/`libm`, and explicit ABI-clean `pal_hal_t` callbacks (`void *ctx`).
2. **Collateral KDF Gap in Upstream `services/keystore` (`VERIFIED FROM SOURCE`):** `services/keystore/src/platform/baosec/store.rs::derive_master_key()` (`lines 153-315`) never reads `COLLATERAL_SECRET` (`slots 261..264`). On a `DEVELOPER_MODE != 0` Dabao (where Baochip keys are erased to `0x03`), `derive_master_key()` derives `master_key` purely from erased `0x03` constants plus public `UUID`/`CP_ID`. Furthermore, `server.rs:17-27` emits `"Collateral is not erased - protocol error for Baochip firmwares!"` (`COLLATERAL.FAIL`) if collateral is populated. A targeted `services/keystore` patch is therefore mandatory before collateral-backed checkpoint security exists.
3. **Exclusive `Reram` Ownership in `PID 3` (`VERIFIED FROM SOURCE`):** On Xous, userland RRAM programming via `bao1x_hal::rram::Reram` claims `IRQARRAY11_IRQ` (`libs/bao1x-hal/src/rram.rs:21-36`), which `services/keystore` already claims at startup (`server.rs:14`), while `bao1x-hal-service` exposes no RRAM RPC (`VERIFIED FROM SOURCE`). Consequently, **checkpoint RRAM writes must route through `services/keystore` (or an explicitly redesigned RRAM owner)** rather than calling `bao1x-hal::rram` from the detached app.

Physical hardware remains on **HOLD** until M3.0.1 Question #1 (`v0.10.0-61-g5397e1b48` `boot0` upgrade safety on Dabao A0) is resolved and the Xous/`keystore` integration passes offline build/emulation verification.

---

## 1. Recommended Xous / C99 Architecture

### Trust-Boundary and Privilege Architecture

Per [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md), `boot1` locks `Coreuser` before launching `loader`/Xous such that `Fw0` partitions (`COLLATERAL_SECRET`, slots `261..264`) are readable **only** by `ASID 3` (`PID 3`, `services/keystore`) (`VERIFIED FROM SOURCE`). PALIMPSEST therefore splits into an **untrusted/application domain** (detached app, `ASID > 3`, `PartitionAccess::Fw1`) and a **trusted keystore/RRAM domain** (`PID 3`, `ASID 3`, `PartitionAccess::Fw0`).

```mermaid
flowchart LR
    subgraph Host["Laptop Observer (Optional USB CDC/HID)"]
        PY["Observer / Console Client"]
    end

    subgraph XousApp["Detached Xous App (ASID > 3, Fw1)\npalimpsest-xous @ APP_RRAM_START (0x602F_FD00)"]
        RS["Rust Thin Host\n(main, worker thread >=32 KiB stack,\nusb-bao1x, pal_hal_t adapter)"]
        C99["libpalimpsest.a (ISO C99, RV32IMAC ilp32)\npal_sim_t (136,576 B static BSS)\npal_sim_step / pal_checkpoint / pal_obs"]
        RS <-->|"extern 'C' FFI\n&pal_hal_t + pal_sim_t*"| C99
    end

    subgraph KernelServices["Xous Resident Services (Baochip Dabao)"]
        KS["PID 3: services/keystore (ASID 3 -> Fw0)\n- COLLATERAL_SECRET (slots 261..263)\n- COLLATERAL_PUBLIC (slot 264)\n- APP_OWC (128..255) & Open App Slots\n- Reram + IRQARRAY11_IRQ Owner\n- [PATCH] Collateral KDF + AEAD/HMAC + Ckpt RRAM IPC"]
        HAL["bao1x-hal-service\n(TRNG, preemption, clocks, IOX)"]
        TT["PID 2: xous-ticktimer (ms, sleep, ver)"]
        USB["usb-bao1x + xous-log\n(USB Serial Console / Telemetry)"]
    end

    subgraph NonVolatile["On-Chip Non-Volatile Storage"]
        ACRAM["ACRAM Data Slots\nFw0: 261..263 Secret | Open: 264 Public\nOpen App Slots: 384..1920 (49,152 B)"]
        RRAM["RRAM APP Window (0x602F_FD00..0x603DA000)\nXIP Code + Dual 128 KiB Ckpt Slots (256 KiB)"]
    end

    RS -->|"IPC: Key/Seal/Verify/OWC/Ckpt-RRAM"| KS
    RS -->|"IPC: hardware TRNG words"| HAL
    RS -->|"IPC: millis / sleep"| TT
    RS -->|"IPC: log / serial frames"| USB
    USB <-->|"USB Serial Console"| PY
    KS -->|"ASID 3 hardware ACL"| ACRAM
    KS -->|"IRQARRAY11_IRQ + add_range()"| RRAM
```

### Design Rationale and Alternative Rejection

| Architecture Option | `COLLATERAL_SECRET` Access (`Fw0`) | Code Reuse of C99 Engine | RRAM Write Path | Verdict |
|---|---|---|---|---|
| **A. Pure Baremetal C99 (`ASID 0`)** | **Denied** (`Coreuser::protect()` maps `ASID 0 -> Fw1`) (`VERIFIED FROM SOURCE`) | 100% | Direct M-mode `rram.c` | Rejected for collateral security (M3.0.1) |
| **B. Full Rewrite in Rust (`Xous` native)** | Via `keystore` (`PID 3`) | 0% (loses verified 1:1 PCG32/M2 conformance) | Via `keystore` IPC | Rejected (unnecessary rewrite & conformance risk) |
| **C. Recommended: Thin Rust Detached Xous App + `libpalimpsest.a` + `keystore` IPC** | **Preserved in `PID 3`**; app never maps `Fw0` (`VERIFIED FROM SOURCE`) | **100%** of 17 C99 core files (`VERIFIED FROM SOURCE`) | Via patched `keystore` (`PID 3`) `Reram` IPC | **Recommended** (`INFERRED`) |

### Peripheral Access Mapping on Dabao (`VERIFIED FROM SOURCE`)

- **Services started on `dabao` (`xtask/src/main.rs:1022-1025`):** `xous-ticktimer`, `keystore`, `xous-log`, `xous-names`, `usb-bao1x`, `bao1x-hal-service`.
- **TRNG (`pal_hal_t::entropy_words_fn`):** Provided by `bao1x_hal_service::trng::Trng` (`apps-dabao/dabao-console/src/cmds/trng_cmd.rs`, `services/bao1x-hal-service/src/lib.rs`).
- **Time & Preemption (`pal_hal_t::millis_fn`):** `ticktimer::Ticktimer::new()` (`apps-dabao/dabao-console/src/main.rs:13`) and `hal.set_preemption(true)` (`main.rs:17`, yielding cleanly during long `pal_sim_run` batches).
- **Observer Console (`pal_hal_t::diag_write_fn`):** `log_server::init_wait()` + `usb_bao1x::UsbHid::new()` + `usb.serial_console_input_injection()` (`dabao-console/src/main.rs:10, 23-24`, `apps-dabao/helloworld/src/main.rs:3-13`). Because `pal_obs_emit_tick_telemetry` emits raw binary frames (`0x50 0x4C ...`) (`c_runtime/src/pal_observer.c:118-159`), a text-console transport must either base64/hex-frame packets cleanly or route over dedicated USB CDC/HID packets (`INFERRED`).
- **Non-Volatile Checkpoint Storage (`pal_hal_t::nv_read_fn` / `nv_write_page_fn`):** `bao1x-hal-service` has **no RRAM service** (`services/bao1x-hal-service/src/lib.rs` only exposes `UdmaGlobal`, preemption, `Rtc`, `Adc`, `ClockManager`, `trng`, `Iox`, `ifram`) (`VERIFIED FROM SOURCE`). `services/keystore/src/platform/baosec/server.rs:14` instantiates `Reram::new()`, claiming hardware `HW_RRC_BASE` and `IRQARRAY11_IRQ` (`libs/bao1x-hal/src/rram.rs:21-36`). Thus, `nv_*` in Xous cannot use `bao1x_hal::rram` directly inside the detached app and **must** call a `keystore` IPC endpoint backed by `rram.add_range(...)` (`libs/bao1x-hal/src/rram.rs`).

---

## 2. Application Lifecycle and FFI Design

### Xous Detached-App Build & Packaging Pipeline (`VERIFIED FROM SOURCE`)

`xtask/src/main.rs:1006-1042` configures the `dabao` image target:
- Compiles Rust binaries targeting `riscv32imac-unknown-xous-elf` (`xtask/src/builder.rs`, `.cargo/config.toml` sets `--cfg crossbeam_no_atomic_64` and `curve25519_dalek_backend="u32e_backend"`).
- Packs user applications from `apps-dabao/` (or cratespecs passed on CLI) using `xous-create-detached-app` (`tools/src/bin/xous-create-detached-app.rs:1-88`), converting standard ELF `SHF_ALLOC` sections into XIP-aligned `MiniElf` streams via `read_minielf` (`tools/src/elf.rs:401-522`).
- Places the signed detached app bundle (`apps.img`, signed via `xous-sign-image --function-code app`) at `APP_RRAM_START = 0x6000_0000 + 0x30_0000 - 0x300 = 0x602F_FD00`, with total region capacity `APP_RRAM_LEN = 0xD_A000 + 0x300 = 893,696 B` (`libs/bao1x-api/src/offsets/dabao.rs:25-27`).
- **Observed `xtask` Quirks to Account For (`VERIFIED FROM SOURCE`):**
  1. `xtask/src/builder.rs:1597` writes `apps.img` via `xous-sign-image` (`lines 1570-1595`) but returns `app_image` (`app-presign.img`) from `create_detached_image()`.
  2. Unlike `loader`/`kernel`, `create_detached_image()` (`builder.rs:1569-1595`) does not pass PQ (`--pq-key`) arguments.

### ABI Compatibility: GCC RV32 C99 -> Rust `riscv32imac-unknown-xous-elf`

| Parameter | PALIMPSEST C99 (`build_rv32.ps1:25-30`) | Xous User Target (`xous-core` `dev`) | Compatibility Verdict |
|---|---|---|---|
| Architecture | `-march=rv32imac_zicsr_zifencei` (`M`+`A`+`C`, no `F`/`D`) | `riscv32imac-unknown-xous-elf` | **Compatible** (`VERIFIED FROM SOURCE`) |
| Calling Convention | `-mabi=ilp32` (32-bit pointers/int, soft-float) | `ilp32`, `extern "C"` | **Compatible** (`VERIFIED FROM SOURCE`) |
| C Standard / Libc | `-std=c99 -Os -ffreestanding -fno-tree-loop-distribute-patterns` | No C stdlib linked inside detached Rust Xous crate | **Zero libc needed** (`VERIFIED FROM SOURCE`) |
| Headers Used | Strictly `<stdint.h>`, `<stddef.h>`, `<stdbool.h>` across all 17 `.c` & 17 `.h` files | Provided by GCC freestanding / clang compiler headers | **Self-contained** (`VERIFIED FROM SOURCE`) |
| Math / `libm` | Integer-only tick loop; `pal_freestanding_log2` in `pal_metrics_summary.c` avoids `<math.h>` / `__errno` | Avoids `__errno` TLS symbol errors | **Compatible** (`VERIFIED FROM SOURCE`) |
| Heap Allocation | None (`pal_sim_t` static/caller-owned, internal slot/memory arenas fixed-size) | Rust app allocates `pal_sim_t` statically in `.bss` (`static mut`) | **Zero malloc** (`VERIFIED FROM SOURCE`) |

> **Xous Build Note (`INFERRED`):** A new detached crate `palimpsest-xous` can compile the 17 unmodified `c_runtime/src/*.c` files directly in `build.rs` via `cc::Build` targeting `riscv-none-elf-gcc` (with `-march=rv32imac_zicsr_zifencei -mabi=ilp32 -std=c99 -Os -ffreestanding -fno-tree-loop-distribute-patterns`), emitting `libpalimpsest.a` into Cargo's link search path without maintaining a duplicate copy of the C source. *(Compatibility between host `clang`/`cc` crate discovery and `xpack-riscv-none-elf-gcc` in Xous's build environment should be verified in a dry host build.)*

### Minimal Detached-App Lifecycle

Following `apps-dabao/dabao-console/src/main.rs:9-39`:
1. **Startup & Service Bindings (`main()`):**
   - `log_server::init_wait().unwrap();` and `log::set_max_level(log::LevelFilter::Info);`
   - Connect to `xous-ticktimer`, `bao1x-hal-service::Hal`, `xous-names`, `keystore::Keystore::new(&xns)`, and `usb_bao1x::UsbHid::new()`.
   - Call `hal.set_preemption(true)` so long simulation ticks do not starve USB/logging/keystore IPC.
2. **Recovery & Worker Thread Spawn:**
   - Do **not** run `pal_sim_run` or `pal_checkpoint_recover` directly on an under-sized thread stack. Spawn a dedicated simulation worker thread via `std::thread::Builder::new().stack_size(32 * 1024)` (or `xous::create_thread_4` pattern shown in `dabao-console/src/cmds/aes_cmd.rs:285-292`, exact Xous `std` default stack size is `UNKNOWN` without checking `xous-rs` crate source).
   - Worker probes persistent slots via keystore-backed `nv_read`, executes `pal_checkpoint_recover` if a valid authenticated slot exists, or initializes `pal_sim_init(...)` from static founder templates + `pal_hal_t` hardware entropy seeding.
3. **Tick Execution, Yield & Checkpoint Loop:**
   - Inside a command-controlled loop (driven by USB console commands or autonomous cadence):
     - Execute `pal_sim_step(&mut SIM, &mut tm)` in `extern "C"`.
     - Feed watchdog / sleep briefly or check USB control messages between ticks.
     - Periodically call `pal_obs_emit_tick_telemetry` (routing `diag_write_fn` through USB serial framing) and trigger an authenticated checkpoint save.
4. **Parked Main Thread:**
   - `main()` blocks cleanly on a dummy `xous::receive_message(dummy_sid)` server loop (`dabao-console/src/main.rs:34-39`), avoiding accidental process exit (`xous::terminate_process`).

### C99 FFI Surface & `pal_hal_t` Adapter Contract

All required C entry points already exist cleanly in `c_runtime/include/palimpsest/` (`VERIFIED FROM SOURCE`):

- **Simulation Lifecycle (`pal_simulation.h:102-135`):**
  - `void pal_sim_config_default(pal_sim_config_t *cfg);`
  - `pal_status_t pal_sim_config_validate(const pal_sim_config_t *cfg);`
  - `pal_status_t pal_sim_init(pal_sim_t *sim, const pal_sim_config_t *cfg, const pal_genome_t *founder_templates, size_t template_count);`
  - `pal_status_t pal_sim_step(pal_sim_t *sim, pal_tick_metrics_t *out_metrics);`
  - `pal_status_t pal_sim_get_summary(const pal_sim_t *sim, pal_run_summary_t *out_summary);`
  - `pal_status_t pal_sim_run(pal_sim_t *sim, pal_tick_metrics_t *out_tick_history, size_t max_tick_history, pal_run_summary_t *out_summary);`
- **Summary & Telemetry (`pal_metrics_summary.h:39-45`, `pal_observer.h:56-62`):**
  - `pal_metrics_summarize_tick`, `pal_metrics_summarize_run`, `pal_obs_emit_tick_telemetry`
- **HAL Vtable (`pal_hal.h:30-49`, `#[repr(C)]` FFI struct passed with `ctx = &mut XousHalCtx`):**
  - `millis_fn` -> `Ticktimer::elapsed_ms()`
  - `wdt_feed_fn` -> cooperative yield / ticktimer heartbeat (or WDT IPC if exposed)
  - `entropy_words_fn` -> `bao1x_hal_service::trng::Trng::get_u32()`
  - `nv_read_fn` / `nv_write_page_fn` (`PAL_HAL_NV_PAGE_SIZE = 32U`) -> either `keystore` checkpoint-RRAM IPC directly, or an in-RAM staging page buffer flushed by Rust AEAD/HMAC checkpoint sealing (Section 5)
  - `mem_info_fn` -> report Dabao SRAM (`2,097,152 B`), runtime size (`136,576 B`), thread stack (`32,768 B`), and checkpoint NV slot size (`262,144 B`)
  - `diag_write_fn` -> USB console / `log` sink

---

## 3. Exact Keystore API Capabilities (`PID 3`)

Inspected from `services/keystore/Cargo.toml`, `services/keystore/src/main.rs`, `services/keystore/src/lib.rs`, `services/keystore/src/platform/baosec/{server.rs, store.rs}`, and `libs/keystore-api/src/` (`VERIFIED FROM SOURCE`):

- **Server Name & Dabao Connection Policy:** `SERVER_NAME_KEYS = "_Keystore server_"` (`keystore-api/src/lib.rs`). Under `board-dabao` (`services/keystore/src/main.rs:24-25`), `xns.register_name(SERVER_NAME_KEYS, None)` imposes **no client count cap** (unlike `board-baosec`'s `Some(5)`).
- **`board-dabao` Cargo Feature Set (`services/keystore/Cargo.toml:139-146`):** Enables `utralib/bao1x`, `keystore-api/gen2`, `bao1x-hal`, `bao1x-hal-service/board-dabao`, and `app-keys`. Crucially, **`owc-inc` and `swap` are NOT enabled**.

| IPC Opcode (`keystore-api/src/gen2.rs`) | Client API (`services/keystore/src/lib.rs`) | Server Implementation (`baosec/server.rs`, `store.rs`) | `board-dabao` Availability | Security / Capability Notes |
|---|---|---|---|---|
| `AesOracle = 4` | `BlockCipher` / `BlockEncrypt` / `BlockDecrypt` traits | `HKDF-SHA256(None, master_key).expand(domain)` -> `Aes256` **ECB** (16 B or `PAR_BLOCKS = 16` = 256 B) (`store.rs`) | Enabled | **Unauthenticated ECB oracle only.** Not suitable as standalone storage encryption/MAC without caller mode+MAC construction. |
| `AesKwp = 5` | `wrap_key(data)` / `unwrap_key(wrapped)` | `aes_kw::KekAes256` RFC 5649 using `self.master_key`, max payload `MAX_WRAP_DATA = 2048 B` (`keystore-api/src/common.rs`) | Enabled | Authenticated encryption/wrap of small secrets (`<= 2048 B`, e.g., 256-bit `K_ckpt`). *Note:* source comment at `common.rs:89-93` warns `KeyWrapper` drop does not zeroize due to `rkyv` `CheckBytes`. |
| `Ephemeral = 256` | `set_ephemeral_key` / `get_ephemeral_key` | 192-bit volatile `buram` secret | Enabled | **Lost on reset/power loss.** Cannot protect across cold-boot RRAM checkpoints. |
| `GetFlags = 512`, `SetFlags = 513` | `get_flags` / `set_flags` | Persistent keystore flags | Enabled | Metadata flags only. |
| `GetOneWayCounter = 768`, `IncOneWayCounter = 769` | `get_owc` / `get_owc_decoded` / `inc_owc` / `inc_owc_coded` | Allows offsets `>= APP_OWC_BEGIN` (`128..=255`) unconditionally; `< 128` gated on `owc-inc` (`server.rs`) | Enabled for `128..=255` | Suitable for hardware monotonic epoch / anti-rollback binding (`APP_OWC_BEGIN = 128`, `common.rs:312`). |
| `AppKeyOp = 1024` | `read_app_key(idx)` / `write_app_key(idx, data)` | Direct read/write of `32 B` `Open` slots in `common::APPLICATION` (`384..1920`, `1,536` slots = `49,152 B`) | Enabled (`app-keys`) | **Unencrypted `Open` RRAM/ACRAM data slots** shared with BIO (`apps-dabao/dabao-console/src/cmds/bio.rs` uses slots `0..123`). Total capacity `49 KiB < 256 KiB` checkpoints. |
| `EnsureSwapEncryption = 1536` | `ensure_swap_encryption` | `Aes256GcmSiv` key setup for external SPI swap | **Disabled** (`swap` off) | `Aes256GcmSiv` exists in `keystore` dependencies, but only compiled when `swap` feature is active (`Cargo.toml:107-112`). |
| `Bootwait = 4096` | `bootwait(enable)` | Toggles `BootWaitCoding` in RRAM | Enabled | Preserves `boot1` recovery wait. **Must not disable carelessly during dev.** |
| `IsDeveloper = 4097` | `is_developer()` | Reports `DEVELOPER_MODE` state | Enabled | Diagnostic check only. |

**Capabilities Explicitly ABSENT from Upstream `keystore-api` (`VERIFIED FROM SOURCE`):**
- No `HMAC-SHA256` or `HKDF` key-derivation RPC.
- No streaming `AES-GCM` / `AES-GCM-SIV` encrypt/decrypt RPC.
- No arbitrary `Reram` slice write/read service RPC (`Reram` instance stays locked inside `keystore::server`).

---

## 4. Collateral KDF Implementation Status

A line-by-line inspection of `services/keystore/src/platform/baosec/server.rs` and `store.rs` establishes that **third-party collateral KDF is NOT implemented in upstream Xous (`VERIFIED FROM SOURCE`)**:

1. **`derive_master_key()` Ignores `COLLATERAL_SECRET` (`store.rs:153-315`):**
   - `derive_master_key()` reads `ROOT_SEED`, `NUISANCE_KEYS_0`, `NUISANCE_KEYS_1`, `CHAFF_KEYS`, `UUID`, and `CP_ID`, constructs an HKDF info string (`"sec"` or `"dev"`, plus `"oem"` / `"tampered"` suffixes), and derives `self.master_key` via `Hkdf::<Sha256>`.
   - It checks `ct_xor == 0` over Baochip key material; when erased (`0x03`, as happens during developer-mode transition), lines `299-302` assert `DEVELOPER_MODE != 0` and proceed using the erased `0x03` constants plus public `UUID`/`CP_ID`.
   - **`COLLATERAL_SECRET` (`slots 261..264`, `common.rs:382-383`) is never read or mixed into `Hkdf::<Sha256>` anywhere in `derive_master_key()`.**
   - **Security Consequence (`INFERRED`):** Under stock `keystore`, even if `boot1` (`thirdparty` feature) correctly provisions TRNG secrets into `COLLATERAL_SECRET` (`slots 261..263`), `keystore`'s `master_key` on a developer-mode Dabao carries **zero secret entropy** — anyone knowing `UUID`/`CP_ID` (which `audit` prints and USB/host code can query) can recompute `master_key`!
2. **`server.rs` Rejects Non-Erased Collateral (`server.rs:14-27`):**
   - At boot, `server.rs` runs `store.is_collateral_erased()` (comparing `COLLATERAL_ERASURE_ALIAS` `slots 261..265` against `[ERASE_VALUE; 4 * 32]`).
   - If collateral IS populated (the exact intended steady state of a third-party `boot1`!), `server.rs:23-26` logs `"Collateral is not erased - protocol error for Baochip firmwares!"` and emits `COLLATERAL.FAIL` (`VERIFIED FROM SOURCE`), though it continues running the server loop rather than halting.

**Required Behavior for PALIMPSEST (`INFERRED`):**
To satisfy Baochip's third-party collateral condition (`common.rs:372-375`: *"incorporate at least one of the keys in slots 261, 262, or 263 into their root key mechanism"*), a project-specific patch to `services/keystore/src/platform/baosec/{store.rs, server.rs}` is **mandatory**:
- When compiled with a `thirdparty-collateral` / `palimpsest` feature (or when `OEM_MODE != 0`), read `COLLATERAL_SECRET` (`261..263`) via `ASID 3` `Fw0` mapping, **fail closed** (refuse key derivation / sealing) if `COLLATERAL_SECRET` matches `ERASE_VALUE` (`0x03`) or all-zeros, and include `COLLATERAL_SECRET` bytes directly in `Hkdf::<Sha256>` IKM alongside `BOOT1_RECEIPT_SLOTS` / `UUID` / `CP_ID` / `OEM_MODE`.

---

## 5. Checkpoint Authentication Design

### Current C99 Gap: Integrity vs. Authentication (`VERIFIED FROM SOURCE`)

`c_runtime/src/pal_checkpoint.c` implements a crash-consistent dual `128 KiB` ping-pong checkpoint engine (`PAL_CKPT_MIN_SLOT_BYTES = 131,072 B`, total `256 KiB` = `262,144 B`) (`pal_checkpoint.h:20-25`, `docs/reram_persistence_design.md`):
- **4-Stage Atomic Protocol:** (1) Invalidate inactive slot commit footer (`0xFF`), (2) Write `32 B` header (`PALC`, `commit_seq`, `payload_len`, `payload_crc32`, `header_crc32`), (3) Stream `~25–114 KiB` compact simulation state in `32 B`-aligned pages, (4) Write atomic `32 B` commit footer (`COMT`) **last**.
- **Limitation (`VERIFIED FROM SOURCE`):** `pal_checkpoint.c` only computes **IEEE 802.3 CRC32**. CRC32 catches partial writes and random bit flips, but gives **zero cryptographic authenticity or confidentiality** — any unprivileged process or physical/software RRAM modifier can forge a valid `COMT` footer and `payload_crc32` without possessing `COLLATERAL_SECRET`.

### Comparison of Keystore-Backed Checkpoint Architectures

| Property | Option A (Recommended): Authenticated Checkpoint Envelope + RRAM Service inside `PID 3` (`keystore`) | Option B (Hybrid Transitional): `AesKwp`-Wrapped `K_ckpt` + App-Side AEAD (`Aes256GcmSiv` / `HMAC`) |
|---|---|---|
| Raw `COLLATERAL_SECRET` exposure | **Never leaves `PID 3`** | **Never leaves `PID 3`** |
| Derived `K_master` / `K_ckpt` exposure | **`K_master` and `K_ckpt` stay inside `PID 3`**; detached app never sees symmetric key material | `K_master` stays inside `PID 3`; wrapped `K_ckpt` unwrapped temporarily inside app RAM |
| Encryption + Authentication | **Full AEAD (`AES-256-GCM-SIV`)** or Encrypt-then-MAC (`HMAC-SHA256`) inside `PID 3` | Full AEAD in Rust wrapper (`palimpsest-xous`) using `AesKwp`-unwrapped `K_ckpt` |
| Anti-rollback binding | **Hardware-enforced `APP_OWC` (`128..255`)** checked inside `PID 3` before decrypt/commit | Checked by app + OWC RPC (app trust required if app bypassed before calling `PID 3`) |
| RRAM Persistence Path | Handled cleanly by **`PID 3` (`Reram::add_range` on reserved non-XIP `APP_RRAM` slice)** | **Still blocked on `Reram` / `IRQARRAY11_IRQ` ownership** unless `PID 3` also exports an RRAM page IPC! |
| Patch Scope | Medium (`services/keystore` + `keystore-api`: collateral KDF + AEAD/HMAC + bounded checkpoint RRAM read/write) | High complexity for zero gain over Option A (still requires collateral KDF + RRAM IPC in `keystore`!) |

Because **both** collateral KDF (`store.rs`) **and** `Reram` write ownership (`server.rs` / `IRQARRAY11_IRQ`) already force modifying `services/keystore`, **Option A is strictly superior**: adding an authenticated checkpoint RRAM sealing endpoint to `PID 3` eliminates exposed app-space DEKs completely while leaving `c_runtime/src/pal_checkpoint.c` simple and testable (`INFERRED`).

### Concrete Option A Cryptographic & Storage Design (`INFERRED`)

1. **Key Hierarchy (inside `PID 3`, using patched `COLLATERAL_SECRET`-mixed `master_key`):**
   - `K_ckpt_root = HKDF-SHA256(ikm = COLLATERAL_SECRET[261..263] || UUID || CP_ID, info = "palimpsest-ckpt-v1" || boot1_pk_receipts || oem_flag)`
   - Per-epoch / per-slot AEAD subkey: `K_slot = HKDF-SHA256(ikm = K_ckpt_root, info = owc_epoch_u32 || slot_idx || commit_seq_u64)`
   - Because `boot0` erases `COLLATERAL_SECRET` upon switching to Baochip firmware or another third-party key (`common.rs:362-395`), `K_ckpt_root` is cryptographically bound to the active third-party signing lineage.
2. **Authenticated Storage Options (`pal_checkpoint.c` Preserved Inside Sealed Envelope or Page Adapter):**
   - **Envelope Layout (`256 KiB` total = two `128 KiB` non-XIP RRAM slots in `APP_RRAM`):**
     - Each `128 KiB` slot holds a `32 B`-aligned authenticated header (`magic`, `version`, `owc_epoch`, `commit_seq`, `nonce[12..16]`, `cipher_len`, `header_tag/crc`), ciphertext generated from the `~25–114 KiB` serialized `pal_checkpoint` payload under **AES-256-GCM-SIV** (already in `services/keystore` dependency tree behind `swap`, `services/keystore/Cargo.toml:107-112`) or AES-256-CTR + `HMAC-SHA256`, and a trailing **`32 B` atomic commit footer carrying the full `128-bit` GCM-SIV tag (or `256-bit` HMAC tag) written LAST**.
   - **Why Commit Tag Last?** If power fails mid-stream (`Stage 3`), the old slot remains valid (`commit_seq_old`) and the torn new slot fails AEAD tag verification (`PAL_ERR_CORRUPT` / crypto auth failure) cleanly without touching `out_sim` (`INFERRED`).
   - **Anti-Rollback (`APP_OWC_BEGIN = 128`):** Dedicate `APP_OWC` slot `128` as a coarse epoch counter (`epoch = get_owc(128)`). Authenticated checkpoint AAD includes `epoch` and `commit_seq`. **Wear Discipline:** Do NOT increment OWC on every simulation tick; increment OWC only on explicit lifecycle milestones (e.g., epoch seal / lineage migration / manual reset) so finite one-way counter bits are not exhausted (`INFERRED`).
3. **Why ACRAM `Open` App Slots (`common::APPLICATION`) Cannot Hold Full Checkpoints (`VERIFIED FROM SOURCE`):**
   - `common::APPLICATION` spans slots `384..1920` (`1,536` slots x `32 B` = `49,152 B` total, `common.rs:410-434`), and BIO already reserves offsets `0..122` (`offsets/dabao.rs:61-65`, `3,936 B`), leaving at most `45,216 B` (`~44.1 KiB`). That cannot accommodate dual `128 KiB` (`262,144 B`) checkpoints (`~114 KiB` worst-case payload). However, `Open` slots (`123+`) are well suited for small `32 B`–`64 B` **checkpoint sequence / wrapped-header receipts** if fast audit without scanning `APP_RRAM` is desired (`INFERRED`).

---

## 6. Resource and Memory Implications

### Measured C99 Footprint (`VERIFIED FROM SOURCE` / `VERIFIED FROM DOCUMENTATION`)

From `docs/m2_simulation_conformance.md:53-58`, `docs/FINAL_RELEASE_AUDIT.md:66-72`, and `c_runtime/src/pal_hal.c:213-217`:

| Component | Exact Measured Size (`RV32 -Os`) | Classification | Hardware Limit Reference |
|---|---|---|---|
| `pal_sim_t` static runtime state | **`136,576 B`** (`133.38 KiB`) | `VERIFIED FROM DOCUMENTATION` (`m2_simulation_conformance.md:53`) | `2,097,152 B` (`2 MiB` SRAM -> `6.51%`) |
| Auxiliary C structs (`config`, `tm`, `summary`) | `192 B` + `712 B` + `2,368 B` = `3,272 B` | `VERIFIED FROM DOCUMENTATION` (`m2_simulation_conformance.md:54-56`) | `0.16%` of SRAM |
| C99 core code (`test_sim.elf .text`, `-Os`) | **`38,032 B`** (`37.14 KiB`) | `VERIFIED FROM DOCUMENTATION` (`m2_simulation_conformance.md:57`) | `893,696 B` (`APP_RRAM_LEN` -> `4.26%`) |
| Max reachable static stack (`pal_sim_run` chain) | **`5,472 B`** (`pal_sim_step` = `4,704 B`) | `VERIFIED FROM DOCUMENTATION` (`FINAL_RELEASE_AUDIT.md:67`, `.su` static upper bound) | Dedicated worker thread stack `32,768 B` recommended |
| Max checkpoint stack (`pal_checkpoint_save` / `recover`) | **`~3,300 B`** / **`3,024 B`** | `VERIFIED FROM DOCUMENTATION` (`FINAL_RELEASE_AUDIT.md:68`) | `32 B` streaming writer + `256 B` verify chunk (`pal_checkpoint.c:261-446`) |
| Dual RRAM checkpoint slots (`PAL_CKPT_MIN_SLOT_BYTES x 2`) | **`262,144 B`** (`256.0 KiB`) | `VERIFIED FROM SOURCE` (`pal_checkpoint.h:20`, `reram_persistence_design.md:13`) | `893,696 B` (`APP_RRAM_LEN` -> `29.33%`) |

### Xous & Dabao Budget Reconciliation

- **Available `APP_RRAM_LEN` (`libs/bao1x-api/src/offsets/dabao.rs:25-27`):** `0xD_A300 = 893,696 B` (`872.75 KiB`).
  - Reserving `262,144 B` (`256 KiB`) at the top of `APP_RRAM` (`0x6039_A000..0x603D_A000`) for dual checkpoint slots leaves **`631,552 B` (`616.75 KiB`)** for the signed `palimpsest-xous` detached XIP binary (`~38 KiB` C99 + Rust `std`/IPC wrapper + crypto glue). *(Note: `xtask` detached-app image linker bounds and `apps.img` total byte size remain `UNKNOWN` until offline `cargo xtask dabao` build verification runs.)*
- **Available Physical SRAM (`2 MiB` = `2,097,152 B`):**
  - `pal_sim_t` (`136,576 B`) + `32 KiB` worker stack + `~4–16 KiB` checkpoint stream / IPC page buffers ≈ **`~175–185 KiB`** (`~8.5%` of total 2 MiB SRAM).
  - Exact free SRAM remaining alongside `xous-kernel` and the 6 resident Dabao services (`xous-ticktimer`, `keystore`, `xous-log`, `xous-names`, `usb-bao1x`, `bao1x-hal-service`) is **`UNKNOWN` / `REQUIRES PHYSICAL VALIDATION`** (kernel/service RAM footprint was not built in this read-only phase). However, `dabao` deliberately restricts to only those 6 services specifically `"to save space for the app itself!"` (`xtask/src/main.rs:1021`).
- **Heap & Stack Safety Strategy:**
  - Allocate `pal_sim_t` statically in `.bss` (zero heap fragmentation during multi-hour evolution) OR via one-time `Box::new_zeroed()` at startup.
  - Because `pal_sim_run` statically reaches `5,472 B` and Rust IPC/serializer frames (`xous-ipc` / `rkyv` / AEAD) add call overhead, always run C99 simulation/checkpoint calls on a dedicated thread spawned with **at least `32 KiB` (`32,768 B`) stack** (avoiding overflow risk on small default stacks).

---

## 7. Required Source Changes for a Future Implementation

*(None of these changes have been made during M3.0.2; all C99 engine files remain untouched.)*

| Repository | Target File / Crate | Exact Required Change | Purpose |
|---|---|---|---|
| **PALIMPSEST** | `palimpsest/c_runtime/src/*.c`, `include/palimpsest/*.h` | **ZERO CHANGES** (`VERIFIED FROM SOURCE`) | Existing C99 engine & `pal_hal_t` boundary work unmodified. |
| **PALIMPSEST** | `palimpsest/xous_app/` *(new crate)* | Create `palimpsest-xous` detached Xous app (`Cargo.toml`, `build.rs` compiling `../c_runtime/src/*.c`, `src/main.rs`, `src/ffi.rs`, `src/hal_xous.rs`) | Thin Rust Xous lifecycle, FFI bridge, `usb-bao1x` telemetry, `trng`/`ticktimer`/`keystore` HAL hooks. |
| **xous-core** *(fork)* | `services/keystore/src/platform/baosec/store.rs` | Patch `derive_master_key()` (`lines 153-315`) under `thirdparty-collateral` feature: assert `OEM_MODE != 0`, verify `COLLATERAL_SECRET` (`261..263`) != erased/zero, mix into `Hkdf::<Sha256>` | Enables real hardware-bound root key derivation from `COLLATERAL_SECRET`. |
| **xous-core** *(fork)* | `services/keystore/src/platform/baosec/server.rs` & `libs/keystore-api` | (1) Replace `"COLLATERAL.FAIL"` mismatch for `thirdparty-collateral` builds with explicit collateral-present audit; (2) Add authenticated checkpoint seal/verify/RRAM IPC backed by `Reram::add_range(APP_CKPT_START..APP_CKPT_END)` and `APP_OWC` epoch binding | Keeps `K_ckpt`/`K_master` out of app memory AND solves single `IRQARRAY11_IRQ` ownership of `Reram`. |
| **xous-core** *(fork)* | `libs/bao1x-api/src/offsets/dabao.rs`, `xtask/src/builder.rs` | (1) Partition top `256 KiB` of `APP_RRAM` (`0x6039_A000..0x603D_A000`) for checkpoints or adjust `APP_RRAM_LEN` boundary checks; (2) Fix `create_detached_image()` (`builder.rs:1597`) if signed `apps.img` return path is relied upon | Prevents `apps.uf2` code from colliding with non-XIP RRAM checkpoint slots. |
| **xous-core** *(fork)* | `bao1x-boot/boot1` (`thirdparty`), `bao1x-boot/boot0` / `boot-updater` | Build `v0.10.2+` `thirdparty` `boot1` + countersigned manifest per M3.0.1 after resolving `v0.10.0` `boot0` path | Provisions `COLLATERAL_SECRET` and enforces `Coreuser` `Fw0` isolation (`PID 3`). |

---

## 8. Bootchain Dependencies (Carried Forward from M3.0.1)

Per [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md), physical execution of `palimpsest-xous` with `COLLATERAL_SECRET` protection depends on three bootchain prerequisites:
1. **`v0.10.0-61-g5397e1b48` `boot0` Upgrade Path (`UNKNOWN` / BLOCKER):** Our board's installed `boot0` (`5397e1b48`) predates `Boot1DeveloperState` (`force-stage`), `check_counter_sig()`, `COLLATERAL_PUBLIC`, and PR `#945`. Running `cargo xtask bao1x-boot-updater` for Dabao currently omits `--loader-feature boot0` by default (`xtask/src/main.rs:934-949`). Maintainer guidance is required before touching `0x6000_0000` (`boot0`) on A0.
2. **Third-Party `boot1` (`thirdparty` feature + `--countersign`):** Required so `boot1` sets `OEM_MODE`, provisions `COLLATERAL_SECRET`/`COLLATERAL_PUBLIC` via TRNG, seals `Coreuser` (`ASID 3 -> Fw0`), and runs detached Xous apps (`APPS` / `LOADER` signed with developer's key).
3. **Dabao A0 Silicon Limitation (`VERIFIED FROM SOURCE`):** Because `SFR_RRCCR` bit 12 (`SECURITY_MODE`) can be cleared by M-mode software on A0 stepping (`bao1x-boot/boot0/src/main.rs:64`, `boot-updater/src/rram.rs:22-30`), Dabao A0 serves as a **functional integration prototype**; production-grade physical tamper resistance requires **A1 silicon** + Baochip-signed `boot0`.

---

## 9. Unresolved Maintainer Questions

### New M3.0.2 Xous / Keystore Questions
1. **Upstream `COLLATERAL_SECRET` KDF Design (`VERIFIED FROM SOURCE` gap, design intent `UNKNOWN`):**  
   In `services/keystore/src/platform/baosec/store.rs::derive_master_key()`, `COLLATERAL_SECRET` (`slots 261..263`) is currently unused and `server.rs:23-26` logs `COLLATERAL.FAIL` when collateral is non-erased. Is `betrusted-io/xous-core` interested in an upstream `thirdparty` / `oem` feature PR for `services/keystore` mixing `COLLATERAL_SECRET` into `master_key` when `OEM_MODE != 0`?
2. **Detached-App Non-XIP RRAM Persistence Pattern (`VERIFIED FROM SOURCE` conflict, recommended pattern `UNKNOWN`):**  
   Since `services/keystore` (`PID 3`) owns `Reram::new()` (`IRQARRAY11_IRQ`) and `bao1x-hal-service` has no RRAM server, what is the maintainer-preferred pattern for a `dabao` detached app needing crash-safe RRAM checkpoints (`~256 KiB` in `APP_RRAM`): adding a scoped `add_range(...)` RRAM persistence IPC on `keystore`, or moving non-security RRAM page writes into a dedicated HAL service?
3. **`palimpsest-xous` Memory & Stack Headroom on Dabao (`UNKNOWN` / `REQUIRES PHYSICAL VALIDATION`):**  
   With the 6 `dabao` services running inside `2 MiB` SRAM (`HW_SRAM_MEM`), how much free RAM and maximum detached-app `.bss` + heap does Xous leave on Dabao (i.e., is a `136,576 B` static `.bss` state + `32 KiB` thread stack well within safe margin without swap)? What is the default `std::thread` stack size on `riscv32imac-unknown-xous-elf`?
4. **Detached App Packaging Bugs / PQ Behavior (`VERIFIED FROM SOURCE`):**  
   In `xtask/src/builder.rs:1569-1597`, `create_detached_image()` omits PQ arguments when signing `apps.img` and returns `app-presign.img` instead of `apps.img`. Is that an accidental return bug, and should detached apps remain classic-signed when `REQUIRE_PQ == 0`?

### Carried-Forward M3.0.1 Bootchain Blockers (Reference)
5. Safe `v0.10.0-61-g5397e1b48` -> `v0.10.2+` `boot0` upgrade guidance for Dabao A0 (`bao1`-signed `boot0` vs `dev.key` `--loader-feature boot0`), and any unreported A0 `Coreuser` / `ACRAM` silicon errata (`docs/m3_0_1_bootchain_compatibility.md`, Section 9).

---

## 10. Final Feasibility Verdict

| Question | Verdict | Confidence | Blocking Dependencies |
|---|---|---|---|
| **Can PALIMPSEST C99 run inside a detached Xous app via `extern "C"` FFI without rewriting the engine?** | **YES** | **High** (`VERIFIED FROM SOURCE` C portability + `INFERRED` FFI) | Offline `build.rs` + `cargo xtask dabao` link verification only |
| **Can a Xous detached app authenticate & protect checkpoints with `COLLATERAL_SECRET` using upstream `xous-core` (`19bdc467`) unmodified?** | **NO** | **Definitive** (`VERIFIED FROM SOURCE`) | Upstream `keystore` omits `COLLATERAL_SECRET` KDF, flags non-erased collateral, lacks AEAD/HMAC RPC, and exclusively holds `Reram` (`IRQARRAY11_IRQ`) |
| **Is the patched Xous + `PID 3` `keystore` architecture viable for Milestone 3?** | **YES (Recommended Path)** | **High** (`INFERRED`, pending offline build & hardware validation) | (1) `services/keystore` patch (collateral KDF + AEAD/HMAC + scoped RRAM IPC), (2) offline `xtask dabao` size/link build test, (3) M3.0.1 `v0.10.0` `boot0` maintainer clarification before touching physical Dabao A0 |

**Immediate Safe Engineering Next Step (Offline / Software-Only — Hardware Stays Disconnected):**  
Prototype `palimpsest-xous` + the `services/keystore` `thirdparty-collateral` / checkpoint IPC patch in an offline branch, verify `riscv32imac-unknown-xous-elf` static linking with `c_runtime/src/*.c`, and measure actual compiled `.img` and `.bss`/stack footprints **without** unlocking, connecting to, or flashing the physical Dabao A0 board.
