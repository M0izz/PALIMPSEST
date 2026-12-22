# PALIMPSEST M3.2.0 — Trusted RRAM Service Integration Feasibility

**Status:** Upstream Architecture & Build Feasibility Investigation Complete (`Dabao A0` DISCONNECTED; zero `COM6`, physical hardware, `dabao-sdk`, `xous-core`, or `c_runtime` modifications)  
**Date:** 2026-12-23  
**Upstream Reference Inspected:** `betrusted-io/xous-core` `dev` branch (`9d0e861`)  
**PALIMPSEST Baseline:** [m3_1_3_persistent_reservation_audit.md](m3_1_3_persistent_reservation_audit.md) (`19/19` tests passing in `experiments/m3_1_crypto_probe/`), `c_runtime/` untouched

Every claim in this study carries an explicit evidence classification:
- **VERIFIED FROM SOURCE** — directly observed in `betrusted-io/xous-core` (`9d0e861`) or `palimpsest` files.
- **PROPOSED DESIGN** — interface, layout, or patch specified for future M3.2.1+ implementation.
- **INFERRED** — engineering deduction from verified source logic.
- **UNVERIFIED / REQUIRES PHYSICAL VALIDATION** — target compilation (`xous-elf`), Xous service SRAM headroom, or silicon RRAM behavior not executed locally.

---

## 1. Established Baseline Summary

| Milestone | Scope | Key Outcome / Verified Constraint | Source Reference |
|---|---|---|---|
| **M3.0.1** | Dabao A0 Bootchain | Installed `5397e1b48` `boot0` predates `Boot1DeveloperState` & `check_counter_sig()`; hardware stays on HOLD; `Coreuser::protect()` maps `ASID != 3 -> Fw1` (blocking `COLLATERAL_SECRET`) | [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md) |
| **M3.0.2** | Runtime & Keystore Integration | Thin Rust detached Xous app + unmodified `c_runtime` via `pal_hal_t` FFI is viable; upstream `keystore` omits `COLLATERAL_SECRET` KDF and owns `Reram` / `IRQARRAY11_IRQ` | [m3_0_2_trusted_runtime_feasibility.md](m3_0_2_trusted_runtime_feasibility.md) |
| **M3.0.3 / M3.0.4** | Trusted Security Contract | Selected `Aes256GcmSiv` + `Sha256` + `Hkdf`; fixed `APP_RRAM_LEN = 0xD_A300`; audited `rram.rs` Bug A/B; documented Order X coarse cross-epoch `APP_OWC[128]` rollback bounds | [m3_0_3_trusted_security_architecture.md](m3_0_3_trusted_security_architecture.md) |
| **M3.1.0** | Crypto Feasibility Probe | Pure `no_std` HKDF + `Aes256GcmSiv` verified against RFC 5869/8452 & OpenSSL (`19,876 B .text`, `3,196 B` stack under `fixslice`); `xous-elf` sysroot missing locally (**`PARTIALLY VERIFIED`**) | [m3_1_0_crypto_feasibility.md](m3_1_0_crypto_feasibility.md) |
| **M3.1.1** | Nonce & Protocol Hardening | Fail-closed sequence cap `<= u32::MAX`, canonical `PAL2TRN1` transcript covering all interpretation/recovery fields, buffer `.zeroize()` on every decrypt error | [m3_1_1_nonce_and_protocol_hardening.md](m3_1_1_nonce_and_protocol_hardening.md) |
| **M3.1.2 / M3.1.3** | Persistent Reservation & Audit | Strategy A (dual `32 B` `K_res`-authenticated ping-pong reservations + fail-closed `RecoveryRequired`) audited across 3-domain nonce ledger (`0` collisions, **`CONDITIONALLY RESOLVED`**) | [m3_1_2_persistent_sequence_reservation.md](m3_1_2_persistent_sequence_reservation.md), [m3_1_3_persistent_reservation_audit.md](m3_1_3_persistent_reservation_audit.md) |

---

## 2. PID 3 RRAM Access & Kernel Ownership Analysis (`VERIFIED FROM SOURCE`)

Direct inspection of `services/keystore/src/`, `libs/bao1x-hal/src/rram.rs`, `kernel/src/{mem.rs, syscall.rs}`, `loader/src/{main.rs, phase1.rs, phase2.rs, minielf.rs}`, and `tools/src/bin/xous-create-image.rs`:

```mermaid
flowchart TB
    subgraph Hardware["Baochip-1x Silicon / RRAM (0x6000_0000..0x6040_0000)"]
        APP["[0x602F_FD00..0x6039_9000)\nDetached App XIP Image (apps.img)\nMapped R+X into PID >= 8"]
        RES["[0x6039_9000..0x6039_A000)\nPALIMPSEST Reservation Page (4 KiB)\nResSlot 0/1 (32 B each, Claimed by PID 3)"]
        CKPT["[0x6039_A000..0x603D_A000)\nDual 128 KiB Checkpoint Slots (256 KiB)\nClaimed R+W Exclusively by PID 3"]
        OWC["[0x603D_A000..0x603D_C000)\nONEWAY Counters (Slot 128 = PAL Epoch)"]
        SEC["[0x603E_0000..0x6040_0000)\nACRAM Data Slots (261..263 Fw0 Secret)"]
        CSR["HW_RRC_BASE + IRQARRAY11_IRQ"]
    end

    subgraph Kernel["xous-kernel (PID 1, ASID 1 -> Fw1)"]
        XPT["EXTRA_REGIONS / EXTRA_ALLOCATIONS\n(MREx tracks 4 KiB page ownership by PID)"]
    end

    subgraph PID3["services/keystore (PID 3, ASID 3 -> Fw0)"]
        KS["KeyStore + PalSecState\n- Single Reram instance\n- Exclusive IRQARRAY11_IRQ handler\n- Derives K_res, K_tx, K_commit inside PID 3\n- Owns 4 KiB scratch buffer"]
    end

    subgraph AppProc["palimpsest-xous (PID >= 8, ASID > 3 -> Fw1)"]
        PAL["C99 Engine + Rust HAL\nZero RRAM/Key/OWC[128] direct access"]
    end

    AppProc <-->|"4 KiB MemoryMessage IPC\n(Opcodes 2048..=2058)"| PID3
    PID3 -->|"map_memory(..., R|W)"| Kernel
    Kernel -->|"Claims 65 XPT pages for PID 3;\nMemoryInUse to PID != 3"| RES
    Kernel -->|"Claims 64 pages"| CKPT
    PID3 --> CSR
    PID3 --> OWC
    PID3 -->|"Fw0 HW ACL"| SEC
```

### Concrete Source Findings (Resolving Previous M3.0.4 Kernel Unknowns)

1. **How `PID 3` Instantiates `Reram` & Owns `IRQARRAY11` (`VERIFIED FROM SOURCE`):**
   - `services/keystore/src/platform/baosec/server.rs:14-15` calls `Reram::new()` followed by `KeyStore::init_mappings(&mut rram)`.
   - `libs/bao1x-hal/src/rram.rs:120-165` maps `HW_RRC_BASE` (`4 KiB`, `R | W`), writes `SECURITY_MODE`, maps `HW_IRQARRAY11_BASE` (`4 KiB`, `R | W`), claims `IRQARRAY11_IRQ` (`rram_handler`), and enables software interrupt bit `15`. Because `claim_interrupt` is exclusive per IRQ, no other process (`bao1x-hal-service` has no RRAM API, `services/bao1x-hal-service/src/lib.rs`) can drive RRAM writes cleanly.
2. **Whether `xous-kernel` Permits `PID 3` to Map Checkpoint & Reservation Pages (`VERIFIED FROM SOURCE` — Previously `UNRESOLVED`):**
   - `tools/src/bin/xous-create-image.rs:40-87` registers non-SRAM hardware regions from `hv.regions` — including RRAM — into `MREx` (`EXTRA_REGIONS`, `kernel/src/mem.rs:212-232`). Already proven active because `OneWayCounter` (`0x603D_A000`, `acram.rs:44-50`), `SlotManager` (`0x603E_0000`, `acram.rs:285-291`), and `boot1_header_range` (`0x6002_0000`, `store.rs:64-68`) all use `xous::syscall::map_memory(...)`.
   - In `kernel/src/syscall.rs:843-900` and `mem.rs:627-775, 1046-1089`, calling `xous::syscall::map_memory(Some(phys), None, size, MemoryFlags::R | MemoryFlags::W)` with `phys = 0x6039_9000` and `size = 0x4_1000` (`65 x 4 KiB` pages):
     - Finds the region in `EXTRA_REGIONS` and calls `claim_page(claim_phys, pid = 3)`.
     - Sets `EXTRA_ALLOCATIONS[offset] = Some(PID 3)` with `allow_alias = true` (`mem.rs:1076-1078`, since `is_peripheral_ram` covers only `IFRAM0`/`IFRAM1`, `mem.rs:607-609`).
     - Skips RAM zero-clearing (`syscall.rs:887`, `mm.is_main_memory(phys_ptr) == false`).
     - Maps every page as user `R | W` (`kernel/src/arch/riscv/mem.rs:738-754`) and hands the range to `PID 3`.
   - **Isolation Guarantee (`VERIFIED FROM SOURCE`, `kernel/src/mem.rs:937, 952`):** Once `PID 3` claims `[0x6039_9000 .. 0x603D_A000)` in `EXTRA_ALLOCATIONS`, any `PID != 3` (including `palimpsest-xous`) calling `map_memory` against those physical addresses is rejected with **`Err(xous_kernel::Error::MemoryInUse)`**.
   - **Mandatory Ordering Rule (`INFERRED` from `kernel/src/mem.rs:922-955` & `1076-1078`):** `KeyStore::init_mappings(&mut rram)` runs during boot (`main.rs:27 -> server.rs:14-15`) BEFORE user detached apps can issue syscalls, so `PID 3` claims the pages first. Because `allow_alias = true` forbids unmapping extra regions cleanly, `[0x6039_9000..0x603D_A000)` stays permanently mapped to `PID 3`.
3. **Detached App Partition & Overlap Safety (`VERIFIED FROM SOURCE`):**
   - `xous-create-detached-app.rs:55` subtracts `0x1000` from `APP_RRAM_START - KERNEL_START` (`dabao.rs:26`), placing `apps.img` XIP sections starting at `0x6030_0000` (`0x602F_FD00` holds the `768 B` signature + args).
   - `loader/src/phase2.rs:82-88` and `minielf.rs` map ONLY the pages present in `IniF` ELF sections (`flags & MINIELF_FLG_W == 0` stays in XPT owned by app `PID >= 8`, `.data`/`.bss` copy to SRAM). Therefore, any `apps.img` + optional `3,856 B` PQ trailer ending **`<= 0x6039_9000`** (`627,456 B` ceiling) leaves `[0x6039_9000..0x603D_A000)` 100% unclaimed in `EXTRA_ALLOCATIONS`!
   - *Boot Overlap Enforcement (`PROPOSED DESIGN`):* Add an explicit `xtask` / image-size check asserting `apps.img_end <= 0x6039_9000`, plus `map_memory` failure handling in `PID 3` if any boot section accidentally intruded.
4. **Other System Services / Boot Components (`VERIFIED FROM SOURCE`):**
   - `kernel` (`PID 1`): Does not touch `[0x6039_9000..0x603D_A000)` unless asked by a syscall.
   - `xous-names`, `xous-ticktimer`, `xous-log`, `usb-bao1x`, `bao1x-hal-service`: None instantiate `Reram` or touch `APP_RRAM`.
   - `boot1` (`thirdparty`): Only writes addresses present in `.uf2` blocks; does not erase unused high `APP_RRAM`.

---

## 3. Exact Storage Memory Map (`VERIFIED FROM SOURCE` + `PROPOSED DESIGN`)

| Physical RRAM Range (Inclusive Start .. Exclusive End) | Byte Size | `4 KiB` Pages | Owner / Privilege | Purpose & Alignment Rules |
|---|---|---|---|---|
| `0x6000_0000 .. 0x6002_0000` | `131,072 B` (`128 KiB`) | `32` | Boot ROM / `boot0` | `BOOT0_START` (untouched by Xous runtime) |
| `0x6002_0000 .. 0x6006_0000` | `262,144 B` (`256 KiB`) | `64` | `boot1` | `BOOT1_START` (`PID 3` maps first 4 KiB read-only under `swap` feature, `store.rs:64`) |
| `0x6006_0000 .. 0x6009_FD00` | `261,376 B` (`255.25 KiB`) | `~64` | `loader` | `LOADER_START` |
| `0x6009_FD00 .. 0x602F_FD00` | `2,490,368 B` (`2.375 MiB`) | `608` | `kernel` + `6` resident services | `KERNEL_START` + `xous.img` XIP sections |
| **`0x602F_FD00 .. 0x6039_9000`** | **`627,456 B`** (`612.75 KiB`) | `~153` | Detached App (`PID >= 8`) | `APP_RRAM_START` (`768 B` sig + args + `apps.img` XIP `.text`/`.rodata` starting at `0x6030_0000`; enforced `<= 0x6039_9000`) |
| **`0x6039_9000 .. 0x6039_A000`** | **`4,096 B`** (`4 KiB`) | **`1`** | **`PID 3` (`keystore` Exclusive R+W)** | **`PAL_RES_START` (PROPOSED):** `ResSlot 0` (`0x6039_9000..0x6039_9020`), `ResSlot 1` (`0x6039_9020..0x6039_9040`), `4,032 B` spare for future ring wear-leveling. `32 B` & `4 KiB` aligned |
| **`0x6039_A000 .. 0x603B_A000`** | **`131,072 B`** (`128 KiB`) | **`32`** | **`PID 3` (`keystore` Exclusive R+W)** | **`PAL_CKPT_SLOT0`:** `64 B` Slot Header + `<= 32` chunks (`<= 4,000 B` each, `32 B` aligned) + `2,944 B` slack + `64 B` Commit Footer |
| **`0x603B_A000 .. 0x603D_A000`** | **`131,072 B`** (`128 KiB`) | **`32`** | **`PID 3` (`keystore` Exclusive R+W)** | **`PAL_CKPT_SLOT1`:** Same `128 KiB` ping-pong layout (`end = 0x603D_A000 = RRAM_STORAGE_LEN = ONEWAY_START`) |
| `0x603D_A000 .. 0x603D_C000` | `8,192 B` (`8 KiB`) | `2` | `PID 3` (`OneWayCounter`) | `ONEWAY_START` (`256` counters x `32 B`; **`slot 128`** reserved exclusively for `PAL_EPOCH_OWC`) |
| `0x603D_C000 .. 0x603E_0000` | `16,384 B` (`16 KiB`) | `4` | `PID 3` (`SlotManager`) | `ACRAM_DATASLOT_START` (ACLs for data/key slots) |
| `0x603E_0000 .. 0x6040_0000` | `131,072 B` (`128 KiB`) | `32` | `PID 3` (`Fw0`) / `Open` | `DATA_SLOT_START` (`261..263` `COLLATERAL_SECRET`, `264` `COLLATERAL_PUBLIC`, `384..1920` `APPLICATION`) |

*Check vs `Reram::write_slice` (`rram.rs:395-396`):* `[0x6039_9000 .. 0x603D_A000)` corresponds to RRAM-relative offsets **`0x39_9000 .. 0x3D_A000`**, strictly inside `[BOOT1_START - 0x6000_0000 = 0x02_0000 .. RRAM_STORAGE_LEN = 0x3D_A000)`. Zero overlap with `ONEWAY_START` (`0x603D_A000`)!

---

## 4. Scoped IPC Contract (`libs/keystore-api` & `services/keystore`, `PROPOSED DESIGN`)

### Existing Upstream vs. Proposed Boundary

- **Existing Upstream (`libs/keystore-api/src/gen2_api.rs:13-45`):** `AesOracle = 4`, `AesKwp = 5`, `Ephemeral = 256`, `GetFlags = 512`, `SetFlags = 513`, `GetOneWayCounter = 768`, `IncOneWayCounter = 769`, `AppKeyOp = 1024`, `EnsureSwapEncryption = 1536`, `Bootwait = 4096`, `IsDeveloper = 4097`. **Zero upstream RRAM checkpoint or collateral-KDF opcodes exist.**
- **Caller PID Enforcement (`VERIFIED FROM SOURCE` in `xous-rs/src/definitions/messages/sender.rs:13-16`):**  
  `msg.sender.pid()` extracts `Option<xous::PID>` (`NonZeroU8`) directly from the kernel-populated `MessageSender` word (`data >> 24`). Because `board-dabao` registers `_Keystore server_` with unlimited clients (`server` `main.rs:25`), **`PalimpsestSec` MUST:**
  1. Bind `PalContextHandle`, `tx_handle`, and `rx_handle` exclusively to the calling `PID` (rejecting mismatches with `PalSecErr::AccessDenied`).
  2. Reject external `Opcode::IncOneWayCounter` calls targeting slot `128` (`PAL_EPOCH_OWC`) when `#[cfg(feature = "palimpsest-sec")]` is active so rogue apps cannot wear out PALIMPSEST's epoch counter (`server.rs:129-148`).
- **Fixed-Layout IPC Frames (Zero `.unwrap()` / Zero `rkyv` Panics):**  
  All `MemoryMessage` calls map a single **`4,096 B` aligned page** parsed via fixed `#[repr(C)]` slice checks (`plain_len <= 3,968 B`, `chunks >= 1 && <= 32`) instead of upstream `Buffer::to_original().unwrap()` (`baosec/server.rs:46, 56`).

### Proposed Opcodes (`#[cfg(feature = "palimpsest-sec")]`)

| Opcode | Kind | Caller Request | `PID 3` Response | Hardening / Fail-Closed Behavior |
|---|---|---|---|---|
| `PalSecInit = 2048` | Scalar | `abi_ver=1` | `status`, `ctx_handle`, `protocol_state`, `active_epoch`, `last_seq_lo/hi`, `pub_tag[0..2]` | Validates collateral (`261..264`) + `OEM_MODE != 0`, claims/probes `ResSlot 0/1` & `Ckpt 0/1`, binds `ctx_handle` to `msg.sender.pid()` |
| `PalSecStatus = 2049` | Scalar | `ctx_handle` | `status`, `protocol_state`, `active_epoch`, `owc_remaining`, `last_seq_lo/hi`, `res_health_flags` | Checks `sender.pid() == owner_pid`; reports `RecoveryRequired` / OWC wear state |
| `PalSecProbeSlots = 2050` | `4 KiB` Page | `ctx_handle`, `abi_ver=1` | `status`, `best_slot_idx`, `slot[0..2]` (`valid`, `epoch_rejected`, `epoch`, `commit_seq`, `tick`, `payload_len`) | Purely read-only; verifies `K_commit` + chunk `K_tx` in `PID 3` `4 KiB` scratch (`zeroize` on any fail) before marking `valid` |
| `PalSecSaveBegin = 2051` | Scalar | `ctx_handle`, `target_slot (0\|1)`, `total_chunks`, `total_payload_len`, `tick` | `status`, `tx_handle`, `allocated_epoch`, `reserved_seq_lo`, `reserved_seq_hi` | **M3.1.3 FIX:** Rejects caller-supplied sequences! `PID 3` monotonically allocates `next_seq`, writes `32 B` `ResSlot_alt` + readback verify BEFORE returning `tx_handle` or deriving `K_tx`. Denies if `RecoveryRequired` or exhausted |
| `PalSecSaveChunk = 2052` | `4 KiB` Page | `tx_handle`, `chunk_idx`, `plain_len`, `plaintext[..plain_len]` | `status`, `bytes_written_rram` | Checks monotonic `chunk_idx == next_chunk_idx < total_chunks`, seals into `4 KiB` scratch with `K_tx`, writes strictly as `32 B`-aligned `write_slice`s + explicit readback check |
| `PalSecSaveCommit = 2053` | Scalar | `tx_handle`, `plain_crc32`, `bump_epoch (0\|1)` | `status`, `committed_epoch`, `committed_seq_lo/hi` | Verifies `bytes_sealed == total_payload_len`, seals `CommitHeaderMetadata` (`PAL2TRN1`) + `K_commit`, writes `64 B` footer + full readback, optional OWC bump **last** (`Order X`) |
| `PalSecSaveAbort = 2054` | Scalar | `tx_handle` | `status` | Zeroizes `K_tx`, `K_commit`, and scratch; transitions internal tx cleanly (`last_consumed_seq` remains permanently burned) |
| `PalSecRecoverBegin = 2055` | Scalar | `ctx_handle`, `slot_idx (0\|1)` | `status`, `rx_handle`, `payload_len`, `epoch`, `commit_seq_lo/hi`, `tick` | Authenticates footer (`K_commit`, `PAL2TRN1`) + **all** chunks (`K_tx`) inside `PID 3` scratch + `epoch >= hw_owc` BEFORE unlocking `PalSecRecoverChunk` |
| `PalSecRecoverChunk = 2056` | `4 KiB` Page | `rx_handle`, `chunk_idx` | `status`, `plain_len`, `is_final`, `plaintext[..plain_len]` | Streams decrypted verified chunk (`scratch.zeroize()` unconditionally on any `Err`, zero unauth plaintext leak across IPC) |
| `PalSecResolveRecovery = 2057` | Scalar | `ctx_handle` | `status`, `new_epoch` | Explicitly clears `RecoveryRequired` via `owc.inc(128)` + `EpochFence(new_epoch, 0)` write & readback (`Err(OwcWearLimit)` deadlock if `== 10,000`) |

*(Note: `PalSecAuthObserverTag = 2058` retains observer authentication using `K_pal_id` in `<= 512 B` frame as needed.)*

---

## 5. Mapping M3.1.3 Audit Requirements Onto Xous Constraints

| M3.1.3 Invariant / Rule | How `PID 3` Implements & Enforces It | Upstream Constraint / Adaptation Required |
|---|---|---|
| **Sequence allocated & durable before nonce use** | `PalSecSaveBegin` writes `32 B` `ResSlot_alt` (`K_res(epoch)`) via single `32 B` `write_slice` (`rram.rs`) + full `32 B` readback verify BEFORE `derive_commit_subkeys` or chunk 0 encryption | M3.0.3 §3 allowed app-chosen `commit_seq_lo/hi`; removed cleanly in favor of `PID 3` allocation |
| **Torn / corrupt reservation never reused** | Startup/probe reads `ResSlot 0/1`; any tear/tamper, clone (`diff == 0`), gap `!= 1`, `rec.epoch != hw_owc`, or wiped `Res` alongside checkpoints enters `RecoveryRequired` | Requires `PalSecResolveRecovery` (`owc.inc(128)` + `EpochFence` in `0x6039_9000..0x6039_A000`) |
| **`32 B` RRAM workaround (`rram.rs` Bug A & B)** | Wrapper rejects any non-`32 B`-aligned address or length `!= 32`, invokes `rram.write_slice(off, &buf_32b)` one `32 B` page at a time, and executes an explicit independent volatile readback over the entire `4,000 B` chunk / `32 B` res record | Compensates for `rram.rs:340` (`cur_offset` vs `offset` bug) & `369-373` (32 B readback truncation) without altering upstream `bao1x-hal` if desired (`PROPOSED`) |
| **OWC exclusively controlled by `PID 3`** | Only caller bound by `msg.sender.pid()` (`xous-rs:13-16`) can trigger `PalSecResolveRecovery` / `bump_epoch`; external `IncOneWayCounter(128)` calls blocked | Requires small guard in `server.rs:134` alongside `!cfg!(feature = "owc-inc") && offset < APP_OWC_BEGIN` |
| **3-domain nonce separation** | `K_res` (`b"RS"`), `K_tx` (`0x01`), `K_commit` (`b"CMT"`) never leave `PID 3` | Zero wire format conflicts with M3.1.1/M3.1.3 |
| **Authenticate before IPC plaintext release** | `PalSecRecoverBegin` runs full pass inside `PID 3`'s single `4 KiB` scratch; `open_chunk_in_place` calls `buf.zeroize()` on every failure before IPC buffer writeback | Prevents unauthenticated AES-CTR bytes crossing IPC boundary (`M3.1.1 §6`) |

---

## 6. Target Build Feasibility (`services/keystore` on `board-dabao`)

Inspected from `services/keystore/Cargo.toml`, root `Cargo.toml`, `.cargo/config.toml`, `services/aes/Cargo.toml`, and `services/aes/src/{lib.rs, zkn.rs}`:

| Build Dimension | Verified Upstream Configuration | M3.2 Compatibility Assessment |
|---|---|---|
| **Target triple** | `riscv32imac-unknown-xous-elf` (`.cargo/config.toml:19-20`: `--cfg crossbeam_no_atomic_64`, `curve25519_dalek_backend="u32e_backend"`) | Matches Xous `PID 3` target. **NOT locally built yet** (stable `rustup` lacks prebuilt `riscv32imac-unknown-xous-elf` `core`/`std` sysroot; requires Xous custom toolchain from `xtask install-toolkit`, `E0463` verified in M3.1.0) |
| **Cargo features** | `xtask/src/main.rs:651-656` + `keystore/Cargo.toml:87, 139-146`: `--features board-dabao,bao1x` (plus proposed `palimpsest-sec` gating all new code) | `aes-gcm-siv 0.11.1` (`["alloc", "aes"]`), `hkdf 0.12.4`, `sha2 0.10.8`, `subtle 2.4.1`, `zeroize 1.7.0` are **already unconditional** in `keystore/Cargo.toml:34-65` |
| **AES Crypto backend** | Root `Cargo.toml:191-192` patches `aes` -> `services/aes`. Under `--features bao1x` + `riscv32`, `services/aes/src/lib.rs:57-64` switches from software `fixslice` (`soft.rs`) to **`zkn::Aes256`** (`#[target_feature(enable = "zkn")]` RISC-V scalar crypto asm in `zkn.rs:61+`)! | `zkn::Aes256` implements standard `cipher` traits consumed by `aes-gcm-siv 0.11.1`. Exact binary compilation, `-target-feature +zkn` assembler compatibility, and `.text` delta vs M3.1.0's `19,876 B` `fixslice` remain **`UNVERIFIED`** until `cargo xtask` builds inside the Xous tree |
| **RAM / Stack / IPC sizing** | `KeyStore` uses Xous `std` + `alloc`; `PalSecState` + `4,096 B` scratch + subkeys (~`4.6 KiB` delta) stay heap/`Box`-resident (never on stack). All IPC messages use `1` `4 KiB` `MemoryMessage` page (`Buffer`). | `3,196 B` stack HWM measured for `fixslice` in M3.1.0 (`no_std` RV32); Xous `std` + `zkn` stack and `services/keystore` final ELF `.text`/`.bss` sizes remain **`UNVERIFIED` / `UNKNOWN`** until target build |

---

## 7. Security Boundary Summary

- **Upheld (`VERIFIED FROM SOURCE` + `INFERRED`):**
  - Collateral (`261..263`), `PRK`, `K_ckpt_*`, `K_res`, `K_tx`, `K_commit`, and unauthenticated CTR scratch stay strictly inside `PID 3` (`ASID 3 -> Fw0`).
  - `[0x6039_9000..0x603D_A000)` is kernel-tracked in `EXTRA_ALLOCATIONS` (`PID 3` owner) and inaccessible (`MemoryInUse`) to `palimpsest-xous` (`PID >= 8`).
  - `APP_OWC[128]` protected from external callers via `msg.sender.pid()` + opcode guard.
- **Residual Hardware / Kernel Caveats (`REQUIRES PHYSICAL VALIDATION`):**
  - Upstream `reram.rs:179` tracks offsets via `add_range()` software check + `MMU`; on **Dabao A0**, any compromised **M-mode** image (`boot0`/`loader`/kernel) can still clear `SFR_RRCCR` `SECURITY_MODE`. Production A1 locks `SECURITY_MODE` in hardware.
  - Physical RRAM write-completion / IRQ ordering (`EV_SOFT` bit 15) and endurance under repeated `ResSlot` writes are unverified on silicon.

---

## 8. Blockers, Unresolved Items & M3.2.1+ Roadmap

### Resolved vs. Remaining Blockers
- **RESOLVED in M3.2.0:** `xous-kernel` `map_memory` permission on `[0x6039_9000..0x603D_A000)` (`EXTRA_REGIONS` + `EXTRA_ALLOCATIONS` exclusively for `PID 3`), `xous::MessageSender::pid()` API (`sender.rs:13-16`), and `services/aes` `zkn` backend resolution (`aes/src/zkn.rs`).
- **REMAINING BLOCKERS:**
  1. Offline `riscv32imac-unknown-xous-elf` custom sysroot (`xtask install-toolkit`) & `cargo check` for `keystore --features board-dabao,bao1x,palimpsest-sec`.
  2. Physical Dabao A0 `boot0` (`v0.10.0-61-g5397e1b48`) upgrade clearance before touching hardware (M3.0.1 Question #1).
  3. Silicon validation of `Reram::write_slice` IRQ timing, `32 B` cell wear, and power-cut durability.

### Concrete Implementation Roadmap (Hardware Remains Disconnected)

- **M3.2.1 — Local Xous Fork & Safe `32 B` RRAM Wrapper Validation:**
  1. Obtain full `xous-core` (`9d0e861`) workspace + Xous custom Rust toolchain (`install-toolkit`).
  2. Implement the `32 B`-aligned `write_slice` + full-range readback wrapper (`T-RRAM-1..T-RRAM-6`) in an isolated module in `services/keystore` (`#[cfg(feature = "palimpsest-sec")]`) using mock RRAM storage tests.
  3. Verify `cargo check --target riscv32imac-unknown-xous-elf -p keystore --features board-dabao,bao1x,palimpsest-sec` exits `0` (`zkn` + `aes-gcm-siv`).
- **M3.2.2 — `PalSec` Collateral KDF, Persistent Reservation & IPC Integration (`PID 3`):**
  1. Port M3.1.1/M3.1.3 pure `no_std` state machine (`PalSecSession`, `ReservationRecord`, `PAL2TRN1`) + `COLLATERAL_SECRET` KDF into `services/keystore`.
  2. Add opcodes `2048..=2058` to `libs/keystore-api`, guard `APP_OWC[128]` against non-`PalSec` calls, and bind caller PID via `msg.sender.pid()`.
  3. Run full hosted IPC fault-injection matrix (all M3.1.3 crash cases + malformed/spoofed-PID negative tests).
- **M3.3 — `palimpsest-xous` Detached App + C99 FFI Bridge + `xtask` Layout Guard:**
  1. Create `apps-dabao/palimpsest-xous` (linking unmodified `c_runtime/src/*.c` via `cc`), enforce `apps.img_end <= 0x6039_9000` in build scripts, and run dry `cargo xtask dabao` build to verify `.bss`, XIP size, and total SRAM budget (`< 2 MiB`).
