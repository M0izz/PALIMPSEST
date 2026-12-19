# PALIMPSEST M3.0.3 — Trusted Security Architecture and Service Contract

**Status:** Design & Source-Verified Security Specification (Dabao A0 DISCONNECTED; zero hardware operations; zero existing runtime/SDK files modified; audited under **M3.0.4**)  
**Date:** 2026-12-19  
**Upstream Reference:** `betrusted-io/xous-core` `dev` branch (`19bdc467`)  
**Prerequisite References:** [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md), [m3_0_2_trusted_runtime_feasibility.md](m3_0_2_trusted_runtime_feasibility.md)  
**PALIMPSEST Baseline:** `palimpsest/c_runtime` (17 freestanding ISO C99 modules, RV32 emulator verified)

Every substantive claim in this specification carries an explicit classification:
- **VERIFIED FROM SOURCE** — directly observed in `betrusted-io/xous-core` (`dev`, `19bdc467`) or `palimpsest` source files.
- **PROPOSED DESIGN** — new protocol, data structure, KDF, or service interface specified by this document for future M3.1–M3.5 implementation.
- **INFERRED** — engineering deduction derived strictly from verified source logic.
- **UNVERIFIED** — target compilation, runtime interaction, or dependency compatibility inferred from manifests/code but not executed/built in this milestone.
- **UNKNOWN** — cannot be established from inspected offline sources alone (e.g., partial-clone absent crates `kernel`/`loader`/`xous-rs`).
- **REQUIRES PHYSICAL VALIDATION** — silicon, SRAM/stack, MMU/IRQ latency, or ReRAM electrical behavior requiring verification on physical Dabao hardware.

---

## 1. Security Model

### Trust Domains and Hardware Privilege Boundary

Per [m3_0_1_bootchain_compatibility.md](m3_0_1_bootchain_compatibility.md) and `bao1x-boot/boot1/src/main.rs:479-549`, when running a third-party `boot1` (`thirdparty` feature + countersigned by developer key), the boot chain establishes two hardware-partitioned software domains before launching Xous (`VERIFIED FROM SOURCE`):

```mermaid
flowchart TB
    subgraph Boot["Verified Boot Chain"]
        B0["boot0 (0x6000_0000)\nChecks boot1 & countersig,\nerases COLLATERAL_* if keys change"]
        B1["thirdparty boot1 (0x6002_0000)\nSets OEM_MODE OWC 86 (>0),\nTRNG -> COLLATERAL_SECRET (slots 261,262,263) + COLLATERAL_PUBLIC (slot 264),\nRecords BOOT1_RECEIPT_SLOTS (265..=268),\nRestores ACLs & seals Coreuser::protect() (ASID 3 -> Fw0, others -> Fw1)"]
    end

    subgraph TrustedDomain["Trusted Security Domain (PID 3, ASID 3 -> Fw0)"]
        KS["services/keystore (PID 3)\n- Reads COLLATERAL_SECRET (DataRange(261..264) = {261,262,263})\n- Reads/Inc APP_OWC[128] (scoped to PID 3 for PALIMPSEST)\n- Owns Reram + IRQARRAY11_IRQ\n- [PROPOSED] PalimpsestSec Contexts,\n  Aes256GcmSiv Sealing & Scoped 32B RRAM I/O"]
    end

    subgraph AppDomain["Application Domain (ASID > 3 -> Fw1)"]
        APP["palimpsest-xous Detached App @ 0x602F_FD00\n- Rust Lifecycle, USB Console, TRNG HAL\n- libpalimpsest.a (17 ISO C99 files)\n- pal_sim_t (136,576 B SRAM)\n- ZERO direct access to COLLATERAL_SECRET, keys, or Reram"]
    end

    B0 --> B1
    B1 --> TrustedDomain
    B1 --> AppDomain
    APP <-->|"4 KiB Xous MemoryMessage IPC\nOpaque Handles + Plaintext/Meta Chunks Only"| KS
```

### Verified Collateral Slot & Privilege Semantics (`VERIFIED FROM SOURCE`)

- **`COLLATERAL_SECRET` (`libs/bao1x-api/src/offsets/common.rs:382-383`):**  
  `SlotIndex::DataRange(261..264, PartitionAccess::Fw0, RwPerms::ReadWrite)`. Because Rust `Range` is half-open (`offsets.rs:300, 339`), `len() == 3`: it covers **slots `{261, 262, 263}`** (`3 * 32 B = 96 B`, since `SLOT_ELEMENT_LEN_BYTES = 256 / 8 = 32 B`, `offsets.rs:83`).
- **`COLLATERAL_PUBLIC` (`common.rs:385`):**  
  `SlotIndex::Data(264, PartitionAccess::Open, RwPerms::ReadWrite)` — **slot `{264}`** (`1 * 32 B = 32 B`), intentionally `Open` for `audit` erasure inspection.
- **`COLLATERAL_ERASURE_ALIAS` (`common.rs:388-389`):**  
  `SlotIndex::DataRange(261..265, PartitionAccess::Fw0, RwPerms::ReadWrite)` — **4 slots `{261, 262, 263, 264}`** (`128 B`), used only for one-shot erasure (`sigcheck.rs:685`) and provisioning (`boot1/src/main.rs:521-527`).
- **`PID 3` Access (`libs/bao1x-hal/src/acram.rs:316-357`):** `SlotManager::new()` sets `user_id = coreuser::TRUSTED_USER` iff `xous::process::id() == coreuser::TRUSTED_PID as u32` (`PID 3`, `keystore`), and `SlotManager::read()` verifies `user_id.is_accessible(&acl, &AccessType::Read)`. After `boot1`'s `check_slots()` restores ACLs (`boot1/src/main.rs:533`, `boot1/src/platform/bao1x/slots.rs:87`), `PID 3` can read `COLLATERAL_SECRET` while `ASID != 3` receives hardware `Fw1` denial. *(Note: if an interrupted provisioning left slots `261..=263` with differing ACL words, `SlotManager::get_acl()` returns `Err(AccessError::DataAclInconsistency)`, `acram.rs:450-452`; `PalimpsestSec` must propagate errors cleanly instead of calling `.unwrap()`.)*
- **`OEM_MODE` Meaning & Polarity (`common.rs:276`, `owc.rs:69`, `boot1/src/main.rs:492-495`):** OWC slot **`86`** (`1` slot). **`0` = non-OEM / Baochip**, **`!= 0` = OEM / third-party trust-transferred state** (`thirdparty_init()` calls `owc.inc(OEM_MODE)` if `0`).
- **Erased & Uninitialized Slot Values (`libs/bao1x-hal/src/lib.rs:72`, `bao1x-boot/boot1/src/audit.rs:180`, `slots.rs:36-44`):** `bao1x_hal::ERASE_VALUE: u8 = 0x03` (`boot1/src/repl.rs:910`'s local `7` is test-only). Blank/faulted slots can also hold `0x00` or `0xFF` (or factory checkerboard `{0x00, 0xFF}`).

### Security Invariants (`PROPOSED DESIGN` grounded in `VERIFIED FROM SOURCE` mechanisms)

1. **Non-Disclosure of Secrets:** `COLLATERAL_SECRET` (`{261, 262, 263}`), `PRK`, `K_ckpt_enc`, `K_ckpt_auth`, and `K_pal_id` never leave `PID 3`.
2. **Public Keys/IDs Are Never Secret Entropy:** `DEV_PUBKEY`, `devkey/dev.key`, `BAO1_PUBKEY`/`BAO2_PUBKEY`/`BETA_PUBKEY`, `COLLATERAL_PUBLIC` (`slot 264`), `UUID` (`slot 1`), and `CP_ID` (`slot 3`) are public values (`salt` / `info`) and never substitute for missing `COLLATERAL_SECRET`.
3. **Full-Secret Validation:** Before `HKDF`, `PID 3` inspects **all 96 bytes of `COLLATERAL_SECRET` (each 32-byte slot `{261, 262, 263}` individually) plus all 32 bytes of `COLLATERAL_PUBLIC` (`slot 264`)** — failing closed if any slot is all-`0x03`, all-`0x00`, all-`0xFF`, or strictly `{0x00, 0xFF}` (avoiding `store.rs:172-175`'s 8-byte prefix-only check).
4. **Single Driver Ownership:** `services/keystore` (`PID 3`) remains the sole owner of `bao1x_hal::rram::Reram` and `IRQARRAY11_IRQ`.
5. **A0 vs. A1 Silicon Boundary (`VERIFIED FROM SOURCE`):** On **Dabao A0**, M-mode software can clear `SFR_RRCCR` bit 12 (`SECURITY_MODE`) (`bao1x-boot/boot0/src/main.rs:64`, `boot1/src/audit.rs:46-63`). Dabao A0 therefore validates userland isolation and KDF flow; physical resistance against malicious M-mode/boot code requires **A1 silicon** (`SECURITY_MODE` hardwired on).

---

## 2. Cryptographic Key Hierarchy

### Inventory of Verified Upstream Primitives (`services/keystore/Cargo.toml` & `Cargo.lock`, `VERIFIED FROM SOURCE`)

| Crate / Primitive | Exact Upstream Manifest & `Cargo.lock` State | `no_std` / `alloc` & API Shape | Dabao Build Feasibility |
|---|---|---|---|
| `aes-gcm-siv` (`0.11.1`) | **Unconditional** in `services/keystore/Cargo.toml:49-52` (`default-features = false, features = ["alloc", "aes"]`); `Cargo.lock:45-57` -> `aead 0.5.2`, `aes 0.8.4`, `cipher 0.4.4`, `ctr 0.9.2`, `polyval 0.6.1`, `subtle`, `zeroize` | `default-features = false` + `alloc` (`services/keystore` itself uses Xous `std`); `Aes256GcmSiv::new(&key.into())`, **12 B (`96-bit`) `Nonce`**, **16 B (`128-bit`) `Tag`**, **`encrypt_in_place_detached` / `decrypt_in_place_detached(nonce, aad, &mut buf)`** (`baosec/store.rs:4, 552-617`) | Present unconditionally, but currently imported only under `#[cfg(feature = "swap")]` (`store.rs:3-4`). Compiling `aes-gcm-siv` + `aes/bao1x` on `board-dabao` (`riscv32imac-unknown-xous-elf`) is **`UNVERIFIED`** until M3.1 builds cleanly |
| `sha2` (`0.10.8`) & `digest` (`0.10.7`) | Unconditional (`Cargo.toml:58-59`, `Cargo.lock:6263-6268`: `betrusted-io/hashes` fork) | Standard `Sha256::new()`; compiles on `bao1x` | Verified active (`store.rs:24`) |
| `hkdf` (`0.12.4`) | Unconditional (`Cargo.toml:65`, `Cargo.lock:3482-3488`) | `Hkdf::<Sha256>::new(Some(salt), ikm)` + `.expand(info, &mut okm)` (`store.rs:290-292`) | Verified active in `keystore` |
| `aes` (`0.8.4`, `services/aes`) | Optional (`Cargo.toml:60`), enabled via `bao1x = ["utralib/bao1x", "aes/bao1x"]` (`Cargo.toml:87`); workspace `[patch.crates-io.aes]` | AES-256 block cipher backing `aes-gcm-siv` & `aes-kw` | Enabled by `xtask` `target_bao1x_soc()` (`dev_xtask_builder.rs:461-467`); **`UNVERIFIED`** on `board-dabao` with `aes-gcm-siv` |
| `aes-kw` (`0.2.1`), `zeroize` (`1.8.1`), `subtle` (`2.6.1`) | Unconditional (`Cargo.toml:34, 38, 54`) | `aes-kw` (`<= 2048 B` wrap only; `KeyWrapper` drop non-zeroized at `keystore-api/common.rs:89-93`); `Zeroizing`, `ConstantTimeEq` | Active (`aes-kw` not needed for Option 3) |
| `hmac` (`0.12.1` vs `0.13.0`) | **NOT directly in `services/keystore/Cargo.toml`!** (`Cargo.lock:3491` has `hmac 0.12.1` only transitively under `hkdf 0.12.4`; `slh-dsa-bao1x/Cargo.toml:24` uses `hmac = "0.13"` + `digest = "0.11"` — incompatible with `keystore`'s `digest 0.10.7`) | Not exposed in `keystore` | **HMAC discrepancy resolved (Option 3 below): separate `HMAC-SHA256` primitive removed** |

### Construction Selection & Resolution of HMAC Discrepancy (`PROPOSED DESIGN`)

1. **Rejected — `AesOracle` (`Opcode::AesOracle = 4`):** Unauthenticated AES-256-ECB (`store.rs:380-418`) leaks plaintext structure and provides zero authentication.
2. **Rejected — `AesKwp` (`Opcode::AesKwp = 5`) + App AEAD:** Exposes `K_ckpt` in untrusted `Fw1` app memory, hits `KeyWrapper` non-zeroization (`common.rs:89-93`), and still requires `PID 3` RRAM IPC.
3. **Selected (Removing Separate HMAC Requirement — `PROPOSED DESIGN`):** Use **`Aes256GcmSiv`** (`aes-gcm-siv 0.11.1`) + **`Sha256`** (`sha2 0.10.8`) + **`Hkdf::<Sha256>`** (`hkdf 0.12.4`) — **100% present unconditionally in `services/keystore/Cargo.toml`**, zero new dependencies, and zero manual HMAC code:
   - Each payload chunk (`<= 3,968 B`) is sealed in place via `Aes256GcmSiv::encrypt_in_place_detached` under commit key `K_tx`, producing `(ciphertext, 16 B chunk_tag)`.
   - After all chunks persist, the Commit Footer (`64 B` page) seals the **`SHA-256` transcript digest** `T_slot = SHA-256(header_bytes || chunk_tag_0 || ... || chunk_tag_N-1 || plain_crc32)` as **AEAD `AAD`** using **`Aes256GcmSiv`** keyed with a strictly separate key **`K_commit`** (expanded from `K_ckpt_auth` with `0 B` plaintext -> `16 B` `commit_tag`).
   - Thus **`Aes256GcmSiv` AEAD authenticates both individual encrypted chunks AND the whole-slot commit transcript** with strict cryptographic separation between chunk encryption/auth (`K_ckpt_enc -> K_tx`) and slot commit authentication (`K_ckpt_auth -> K_commit`).
   - `PalSecAuthObserverTag` likewise computes a `16 B` `Aes256GcmSiv` detached tag over the observer frame header + payload passed as `AAD` under `K_pal_id`.

### Key Derivation Tree (`PROPOSED DESIGN`)

Upstream `baosec/store.rs::derive_master_key()` (`lines 153-315`) stays untouched (`VERIFIED FROM SOURCE`: omits `COLLATERAL_SECRET`). `PID 3` runs `PalimpsestRootKdf` separately inside `services/keystore`:

- **`UUID` & `CP_ID` Formats (`VERIFIED FROM SOURCE`):** Both `UUID` (`slot 1`, TRNG-generated in `slots.rs:58-63`) and `CP_ID` (`slot 3`, wafer/lot x/y bytes copied from `IFR_CP_ID_BASE = 0x6040_00A0` in `slots.rs:45-48`) are **`32-byte` raw RRAM byte slices** (`SLOT_ELEMENT_LEN_BYTES = 32`, `offsets.rs:83`). Like `store.rs:258-262`, `PalimpsestRootKdf` feeds the raw `32 B` `UUID` followed by the raw `32 B` `CP_ID` (`64 B` total) as HKDF `salt`, preserving native little-endian/RRAM byte ordering (`audit.rs:88-91` only reverses words for human display).

```text
Inputs read strictly inside PID 3 (ASID 3 -> Fw0):
  IKM  = COLLATERAL_SECRET[261..264]  (slots {261, 262, 263} = 96 B, PartitionAccess::Fw0)
  SALT = UUID[slot 1] (32 B) || CP_ID[slot 3] (32 B)   [raw 64 B hardware slice]
  CTX  = "palimpsest-sec-v1|"
         || u8(owc.get(DEVELOPER_MODE) != 0)
         || u8(owc.get(OEM_MODE) != 0)
         || SHA256(BOOT1_RECEIPT_SLOTS[265..=268] (128 B) || COLLATERAL_PUBLIC[slot 264] (32 B))

Validation Gate (Fail Closed BEFORE HKDF-Extract):
  1. Require owc.get(OEM_MODE) != 0 (OWC 86 set by thirdparty boot1).
  2. Read COLLATERAL_SECRET ({261,262,263}) and COLLATERAL_PUBLIC ({264}); fail cleanly on
     AccessDenied or DataAclInconsistency.
  3. Inspect ALL 4 slots (32 B each): reject if ANY 32 B slot is all-0x03 (ERASE_VALUE),
     all-0x00, all-0xFF, or consists solely of bytes in {0x00, 0xFF}.
  4. On failure: zeroize read buffers, set PalSecState::CollateralUnavailable, deny key/seal ops.

Extract:
  PRK = Hkdf::<Sha256>::new(Some(&SALT), &IKM)   [Zeroizing<[u8; 32]>]

Expand (Purpose & Version Separated 32 B Keys):
  ├── K_pal_id    = HKDF-Expand(PRK, "palimpsest-v1|app-id|"    || CTX, 32)
  │     ├─ Public attestation fingerprint = SHA256("pub-id-v1" || K_pal_id)[0..16]
  │     └─ Observer tag subkey = HKDF-Expand(K_pal_id, "obs-tag-v1|" || CTX, 32)
  │
  ├── K_ckpt_enc  = HKDF-Expand(PRK, "palimpsest-v1|ckpt-enc|"  || CTX, 32)
  │     └─ Per-commit chunk AEAD key:
  │        K_tx     = HKDF-Expand(K_ckpt_enc,  "gcm-siv-chunk-v1|"  || u32_le(epoch) || u64_le(commit_seq), 32)
  │
  └── K_ckpt_auth = HKDF-Expand(PRK, "palimpsest-v1|ckpt-auth|" || CTX, 32)
        └─ Per-commit footer AEAD tag key (distinct from K_tx):
           K_commit = HKDF-Expand(K_ckpt_auth, "gcm-siv-commit-v1|" || u32_le(epoch) || u64_le(commit_seq), 32)
```

---

## 3. Proposed Trusted IPC (`libs/keystore-api` & `services/keystore`)

### Upstream Boundary (`VERIFIED FROM SOURCE`) vs. Proposed Extensions (`PROPOSED DESIGN`)

- **Existing Upstream (`keystore-api/src/gen2.rs`):** `AesOracle = 4`, `AesKwp = 5`, `Ephemeral = 256`, `GetFlags = 512`, `SetFlags = 513`, `GetOneWayCounter = 768`, `IncOneWayCounter = 769`, `AppKeyOp = 1024`, `EnsureSwapEncryption = 1536`, `Bootwait = 4096`, `IsDeveloper = 4097`. **None expose collateral KDF, caller AEAD, or RRAM slice I/O.**
- **Proposed Extensions (`#[cfg(feature = "palimpsest-sec")]`):** Opcodes `2048..=2057` on `_Keystore server_`, keeping all key material inside `PID 3`.
- **Input Hardening (`INFERRED` from `baosec/server.rs:47, 57`):** Unlike upstream `AesOp`/`KeyWrapper` handlers that `.unwrap()` `rkyv` deserialization, `PalimpsestSec` handlers **MUST** use fixed `#[repr(C)]` page slices (`<= 4,096 B` Xous `MemoryMessage`), perform checked integer parsing with **zero `.unwrap()`/`panic!()`**, and return explicit `PalSecErr` codes.
- **Caller & OWC Scoping (`VERIFIED FROM SOURCE` + `UNRESOLVED`):** Because `board-dabao` registers `_Keystore server_` with unlimited clients (`services/keystore/src/main.rs:24-25`), `PID 3` binds each `PalContextHandle` and `APP_OWC[128]` mutations to the caller PID (`xous::MessageEnvelope` sender PID API syntax **`UNRESOLVED`**, requires `xous-rs` inspection in M3.1) and blocks generic `Opcode::IncOneWayCounter` calls targeting PALIMPSEST's reserved OWC slot (`slot 128`) outside `PalSec`!

### IPC Message Contract (`PROPOSED DESIGN`)

| Opcode | Transfer | Request Fields | Response Fields | Error Codes |
|---|---|---|---|---|
| `PalSecInit = 2048` | Scalar | `abi_ver=1`, `reserved` | `status`, `ctx_handle (u32)`, `sec_flags`, `active_epoch`, `pub_tag_lo/hi` | `Ok`, `UnsupportedAbi`, `CollateralUnavailable`, `ContextBusy` |
| `PalSecStatus = 2049` | Scalar | `ctx_handle` | `status`, `sec_flags`, `active_epoch`, `owc_remaining` | `Ok`, `InvalidHandle` |
| `PalSecProbeSlots = 2050` | `4,096 B` page | `ctx_handle`, `abi_ver=1` | `status`, `best_slot_idx (i32)`, `slots[2]` (`valid_auth`, `commit_seq`, `epoch`, `tick`, `payload_len`) | `Ok`, `InvalidHandle`, `IoError`, `Corrupt` |
| `PalSecSaveBegin = 2051` | Scalar | `ctx_handle`, `target_slot (0|1)`, `commit_seq_lo`, `commit_seq_hi`, `tick` | `status`, `tx_handle`, `max_chunk_bytes = 3968` | `Ok`, `CollateralUnavailable`, `InvalidArg`, `TxInProgress` |
| `PalSecSaveChunk = 2052` | `4,096 B` page | `tx_handle`, `chunk_idx (u16)`, `plain_len (<= 3968)`, `plaintext[..plain_len]` | `status`, `bytes_written_rram`, `pages_written` | `Ok`, `InvalidHandle`, `SequenceError`, `PayloadTooLarge`, `IoError` |
| `PalSecSaveCommit = 2053` | Scalar | `tx_handle`, `total_payload_len`, `plain_crc32`, `bump_epoch (0|1)` | `status`, `committed_epoch`, `committed_bytes` | `Ok`, `InvalidHandle`, `LengthMismatch`, `OwcWearLimit`, `IoError` |
| `PalSecSaveAbort = 2054` | Scalar | `tx_handle` | `status` (zeroizes tx subkeys & transcript state) | `Ok`, `InvalidHandle` |
| `PalSecRecoverBegin = 2055` | Scalar | `ctx_handle`, `slot_idx (0|1)` | `status`, `rx_handle`, `payload_len`, `commit_seq_lo/hi`, `tick`, `epoch` | `Ok`, `CollateralUnavailable`, `AuthFailed`, `EpochRejected`, `Corrupt` |
| `PalSecRecoverChunk = 2056` | `4,096 B` page | `rx_handle`, `chunk_idx (u16)` | `status`, `plain_len`, `is_final`, `plaintext[..plain_len]` | `Ok`, `InvalidHandle`, `AuthFailed`, `SequenceError`, `IoError` |
| `PalSecAuthObserverTag = 2057` | `<= 512 B` page | `ctx_handle`, `seq (u16)`, `frame_bytes[..<=140]` | `status`, `nonce_12B`, `gcm_siv_tag_16B` | `Ok`, `CollateralUnavailable`, `InvalidArg` |

- **Sizing & Streaming Gate (`PROPOSED DESIGN`):**
  - Chunk size ceiling: **`3,968 B` plaintext** + `16 B` chunk header + `16 B` `Aes256GcmSiv` tag = `4,000 B` (`125 x 32 B` RRAM pages; trailing partial chunks padded to next `32 B` boundary).
  - With `64 B` Slot Header + `64 B` Commit Footer inside `131,072 B`, up to `32` chunks fit **`126,976 B` max encrypted plaintext** (`32 * 3,968 B`), leaving `2,944 B` headroom.
  - **Authenticate-Before-Release:** `PalSecRecoverBegin` performs a streaming pass in `PID 3`'s single `4 KiB` scratch buffer checking header bounds, `epoch >= min_accepted_epoch`, **every chunk's `Aes256GcmSiv` tag**, and the **Commit Footer `Aes256GcmSiv` tag (`K_commit`, `AAD = T_slot`)** *before* unlocking `PalSecRecoverChunk`, guaranteeing unauthenticated plaintext never enters caller RAM.

---

## 4. ReRAM Ownership and Persistence Architecture

### Exact `APP_RRAM` Boundary & Arithmetic Reconciliation (`VERIFIED FROM SOURCE`)

Recomputing directly from upstream constants:
1. **`APP_RRAM_OFFSET = 0x30_0000`** (`libs/bao1x-api/src/offsets/dabao.rs:25`)
2. **`SIGBLOCK_LEN = 768 = 0x300`** (`libs/bao1x-api/src/signatures.rs:6`)
3. **`APP_RRAM_START = 0x6000_0000 + 0x30_0000 - 0x300 = 0x602F_FD00`** (`dabao.rs:26`)
4. **`APP_RRAM_LEN = 0xD_A000 + 0x300 = 0xD_A300 = 893,696 B`** (`dabao.rs:27`)
   - *Clarification:* `0xD_A000` (`892,928 B`) is only the literal base addend in `dabao.rs:27` representing `0x6030_0000..0x603D_A000`; adding `SIGBLOCK_LEN` (`0x300 = 768 B`) produces the actual length **`0xD_A300 = 893,696 B`**.
5. **Exact End-Exclusive Partition Boundary:**  
   `0x602F_FD00 + 0xD_A300 = 0x603D_A000` == `HW_RERAM_MEM (0x6000_0000) + RRAM_STORAGE_LEN (0x3D_A000)` (`common.rs:16`) == `ONEWAY_START (0x603D_A000)` == `CODESEL_END (0x603D_A000)` (`acram.rs:20, 25`).
   - Therefore, the proposed checkpoint region **`0x6039_A000..0x603D_A000`** (`0x4_0000 = 262,144 B`) sits **exactly inside** `APP_RRAM` (`end = 0x603D_A000` exclusive, ending `0` bytes beyond `APP_RRAM_START + APP_RRAM_LEN`, `262,144 B` before `ONEWAY_START`). Notice `xous-create-detached-app.rs:55` subtracts `0x1000` from `APP_RRAM_START - KERNEL_START` (`0x26_0000`, `dev_xtask_builder.rs:1554`) to place the first XIP ELF section at page-aligned `0x6030_0000` after the `768 B` sigblock + args header.

```text
0x602F_FD00 ┌──────────────────────────────────────────────────────────────┐
            │ Signed Detached App Window (apps.img, 768 B sig @ 0x602F_FD00│  631,552 B (616.75 KiB)
            │ + XIP body starting 4 KiB-aligned at 0x6030_0000; incl. any  │  Must satisfy:
            │ optional 3,856 B PQ trailer <= 0x6039_A000)                  │  img_end <= 0x6039_A000
0x6039_A000 ├──────────────────────────────────────────────────────────────┤  (4 KiB & 32 B aligned)
            │ PALIMPSEST Checkpoint Slot 0 (32 B & 4 KiB aligned)          │  131,072 B (128.00 KiB)
0x603B_A000 ├──────────────────────────────────────────────────────────────┤  (4 KiB & 32 B aligned)
            │ PALIMPSEST Checkpoint Slot 1 (32 B & 4 KiB aligned)          │  131,072 B (128.00 KiB)
0x603D_A000 └──────────────────────────────────────────────────────────────┘  (= RRAM_STORAGE_LEN / ONEWAY_START)
```

### Writability, Overlap, and Kernel Mapping Status

- **`Reram::write_slice` Bounds (`VERIFIED FROM SOURCE`, `rram.rs:395-396`):** Software allows `[0x02_0000 .. 0x3D_A000)` relative to `0x6000_0000`, i.e., `[0x6002_0000 .. 0x603D_A000)` — **permits `0x6039_A000..0x603D_A000`**.
- **Executable / Metadata Overlap (`VERIFIED FROM SOURCE` + `INFERRED`):** Does not overlap `KERNEL_START` (`0x6009_FD00`), `ONEWAY_START` (`0x603D_A000`), `ACRAM_DATASLOT_START` (`0x603D_C000`), or `DATA_SLOT_START` (`0x603E_0000`). `boot1` UF2 flashing (`boot1/src/repl.rs:275-280`) writes only blocks present in the `.uf2`, so an app image whose signed span (including optional `SIGNATURE_PQ_LENGTH = 3856 B`, `signatures.rs:18`) ends `<= 0x6039_A000` (`<= 631,552 B` total) will not touch checkpoint slots.
- **Usable Xous `PID 3` Mapping Status (`UNRESOLVED`):** `Reram::add_range` requires a `4,096 B`-aligned `xous::MemoryRange` mapped via `xous::syscall::map_memory(0x6039_A000, None, 0x4_0000, R | W)`. Whether `xous-kernel` permits `PID 3` to map non-XIP RRAM pages in `0x6039_A000..0x603D_A000` with `MemoryFlags::R | W` (or whether `xous-kernel` reserves `APP_RRAM` or enforces `Coreuser`/MMU rules restricting writable RRAM mappings) is **`UNRESOLVED`** (`kernel/` and `loader/` are absent from offline partial clone; `REQUIRES PHYSICAL VALIDATION`).
- **256 KiB Checkpoint Capacity Fit (`VERIFIED FROM SOURCE` + `INFERRED`):** `pal_checkpoint.c:24-80` + `docs/m2_memory_layout.md:49-152` gives `pal_ckpt_fixed_body_t ≈ 3.1 KiB` + `cells (10x10 = 5,600 B, 16x16 = 14,336 B)` + `living (64 * 216 B = 13,824 B, 128 * 216 B = 27,648 B)` + `lineage (2048 * 44 B = 90,112 B)`. Thus baseline `max_population <= 64` peaks at `~112.6–118.5 KiB` (fits inside `126,976 B` encrypted ceiling), whereas `128` living organisms + `2048` lineage + `16x16` grid yields `~135.2 KiB` and **must be prevented** by bounding Xous `max_population <= 64` (or enlarging `slot_stride_bytes` later).

### Verification of `bao1x_hal::rram::Reram::write_slice` & Exact Workaround (`VERIFIED FROM SOURCE`)

Line-by-line audit of `libs/bao1x-hal/src/rram.rs:231-401` confirms **two concrete upstream bugs in `#[cfg(feature = "std")]` mode**:
1. **Bug A (`rram.rs:340`, ragged end corruption):** On an unaligned or non-32B-multiple trailing slice (`< 32 B`), `#[cfg(feature = "std")] let dest_slice = self.array(offset)?;` reads the **32 B block at initial `offset` instead of `cur_offset`**, overwriting untouched tail bytes at `cur_offset` with stale data from `offset`.
2. **Bug B (`rram.rs:369-373`, silent verification truncation):** `write_slice_retry` calls `let check_slice = self.array(offset)?;`, and `array(offset)` (`rram.rs:244-256`) slices **exactly `ALIGNMENT = 32` bytes**. The equality check `data.len().min(check_slice.len())` therefore **verifies only bytes `0..32`**, silently returning `Ok(data.len())` even if bytes `32..N` failed to program!
- **Partial / Out-of-Bounds Failure Reporting (`rram.rs:258, 376-384, 398`):** Out-of-bounds offset or unmapped `RangeMap` returns `Err(xous::Error::AccessDenied)`; after `ATTEMPTS = 2` failed `32 B` readbacks, `write_slice_retry` returns `Err(xous::Error::InternalError)`. Hardware RRAM cells already written before failure remain mutated on physical silicon.
- **Exact Safe Wrapper Contract (`PROPOSED DESIGN`, assumptions `UNVERIFIED` / `REQUIRES PHYSICAL VALIDATION`):**
  - `PalimpsestSec`'s RRAM writer **MUST** invoke `rram.write_slice(addr, &buf_32b)` strictly with **`addr % 32 == 0` AND `buf_32b.len() == 32`**, one `32 B` hardware line per call (`start_len == 0`, skips Bug A, checks `100%` of the 32 bytes in Bug B, never crosses a `32 B` write unit or `4,096 B` Xous page boundary since `4096 % 32 == 0`), **followed by an explicit independent readback check across the entire written `4,000 B` chunk before finalizing the footer**.
  - **Explicitly `UNVERIFIED` Assumptions Requiring M3.2 Testing & Hardware Validation:** `write_u32_aligned` in `std` mode (`rram.rs:234-240`) writes `self.irq_csr.wo(EV_SOFT, 1 << 15)` asynchronously relative to subsequent instructions if IRQ delivery latency occurs, and `write_slice_retry` (`rram.rs:369`) relies solely on `rram_handler` (`line 94`) for `cache_flush()`. Additionally `self.array(offset)` (`line 256`) assumes `offset` stays `>= 32 B` before `MemoryRange` end. **Do NOT claim physical reliability until validated on silicon.**

### Mandatory M3.2 Offline Persistence Test Matrix (`PROPOSED DESIGN`)
- **T-RRAM-1 (`32 B` Aligned Write):** Single & multi-page `32 B`-aligned chunks succeed and match full independent range readback.
- **T-RRAM-2 (Misaligned / Non-32B Reject):** Offsets `offset % 32 != 0` or lengths `!= 32` are rejected (`InvalidArg`) in the wrapper before calling `Reram`.
- **T-RRAM-3 (Partition Boundary Fence):** `0x6039_A000` (first 32B) and `0x603D_9FE0` (last 32B) succeed; `0x6039_9FE0` (XIP border) and `0x603D_A000` (`ONEWAY_START`) return `AccessDenied` with zero memory modification.
- **T-RRAM-4 (Past-32B Readback Fault):** Inject a mock RRAM bit flip at byte `40` of a multi-block transaction; verify raw `write_slice(>32 B)` misses it whereas the `32 B` chunked wrapper + full chunk readback catches it (`IoError`).
- **T-RRAM-5 (Interrupted Multi-Page Write):** Abort after `K` `32 B` calls mid-slot; verify partial data remains localized to inactive slot without altering committed alternate slot.
- **T-RRAM-6 (Recovery from Incomplete Inactive Slot):** Probe & recover after interrupted `Slot 1` returns authenticated `Slot 0` seamlessly.

---

## 5. Checkpoint Security Protocol and Anti-Rollback Analysis

### Exact Separation of Security Properties

1. **Atomic Checkpoint Commit:** Dual ping-pong slots (`128 KiB` each), inactive footer invalidated (`0xFF`) first, Commit Footer written **LAST** (`pal_checkpoint.c` + `PID 3`).
2. **Cryptographic Authenticity:** Per-chunk `Aes256GcmSiv` tag (`K_tx`) + Commit Footer `Aes256GcmSiv` tag over `SHA-256` transcript (`K_commit`, independent key from `K_ckpt_auth`).
3. **Confidentiality:** `Aes256GcmSiv` encryption of all simulation state & genomes inside `PID 3` (`K_tx` bound to `COLLATERAL_SECRET`). *(Plaintext IEEE CRC32 in header/body is strictly a transport sanity check, zero security.)*
4. **Rollback Detection & `APP_OWC` Reality Check (`VERIFIED FROM SOURCE` + `INFERRED`):**
   - `APP_OWC_BEGIN = 128` (`common.rs:312`, `checks/owc.rs:24`) allocates slots `128..=255` (`128` counters) in a **global hardware array** (`ONEWAY_START = 0x603D_A000`, `acram.rs:20-31`). Each counter holds a decimal `u32` incremented `+1` per call (`acram.rs:173-190`), **capped at `ONEWAY_MAX_VALUE = 10_000`** due to RRAM endurance (`acram.rs:27-28`), returning `OneWayErr::IncFail` upon failure/exhaustion.
   - **Access Scope Finding (`VERIFIED FROM SOURCE`, `baosec/server.rs:129-165`):** By default, ANY Dabao app can call `Opcode::GetOneWayCounter = 768` and `IncOneWayCounter = 769` for `offset >= 128` (`board-dabao` opens `_Keystore server_` to unlimited clients, `keystore/src/main.rs:24-25`). **`PalimpsestSec` MUST reserve `slot 128` inside `PID 3` and reject direct `IncOneWayCounter(128)` from external apps**, otherwise any rogue app could wear out or lock out PALIMPSEST!
   - **Fundamental Impossibility Result (`INFERRED`):** Because RRAM slot writes and `OneWayCounter::inc(128)` are two separate, non-atomic hardware operations, **no protocol using `APP_OWC` alone can guarantee BOTH 100% power-loss availability across all interrupt points AND strict per-checkpoint rollback immunity:**
     - If `APP_OWC` increments **after** Commit Footer (`Order X`), any power loss *after* commit but *before* OWC increment — or any checkpoint written *without* bumping OWC (to respect the `10,000` wear ceiling) — leaves `APP_OWC == E`, allowing an attacker to replay an older valid `epoch E` checkpoint undetected.
     - If `APP_OWC` increments **before** Commit Footer (`Order Y`), power loss during payload write leaves `APP_OWC == E+1` while the only intact backup slot has `epoch == E` -> **availability failure (total data loss)** unless recovery accepts `E`, which restores replay!
   - **Honest Protocol Guarantee (`PROPOSED DESIGN`):** Accept **Order X** (commit slot `epoch E+1` first, *then* bump `APP_OWC[128]` to `E+1` on explicit session close / epoch fence) and classify this accurately as **Coarse Cross-Epoch Anti-Rollback ONLY**: once `APP_OWC[128]` reaches `E+1`, all checkpoints from epochs `<= E` are permanently rejected (`EpochRejected`). Intra-epoch rollback (between OWC increments, or in State #4 below) is **NOT prevented** against a raw RRAM flasher.

### Complete 8-State Power-Loss & Replay Matrix (`INFERRED` from Order X: Commit `epoch E_new` -> Increment `OWC`)

Suppose active valid `Slot A` holds `(epoch = E, commit_seq = N)`, `APP_OWC[128] = E`, and a save targets inactive `Slot B` with `(epoch = E' in {E, E+1}, commit_seq = N+1)`:

| # | State / Fault Point | On-Disk `Slot A` | On-Disk `Slot B` | `APP_OWC[128]` | Recovery Outcome | Rollback / Integrity Verdict |
|---|---|---|---|---|---|---|
| **1** | Power loss before writing `Slot B` | Valid `(E, N)` | Old/blank `<= (E-1, N-1)` | `E` | Recovers `Slot A (E, N)` | **Available**, intact (`>= E`) |
| **2** | Power loss during chunk writes (`PalSecSaveChunk`) | Valid `(E, N)` (untouched) | Invalidated footer (`0xFF`), partial chunks | `E` | Rejects `Slot B` (`Corrupt`), recovers `Slot A (E, N)` | **Available**, intact (`>= E`) |
| **3** | Power loss after all chunks written, before Commit Footer | Valid `(E, N)` (untouched) | Missing/0xFF Commit Footer | `E` | Rejects `Slot B` (`AuthFailed`), recovers `Slot A (E, N)` | **Available**, intact (`>= E`) |
| **4** | Power loss **after** `Slot B (E+1, N+1)` Commit Footer, **before** `OWC` inc | Valid `(E, N)` | Valid `(E+1, N+1)` | **`E`** | Both valid & `>= OWC (E)`; selects highest `(epoch, commit_seq)` -> **`Slot B (E+1, N+1)`** | **Available**, **HOWEVER** if an attacker erases `Slot B` back to `Slot A (E, N)` before OWC rises, `Slot A` still passes `>= E` (**known window**) |
| **5** | Power loss **during** `OWC` `inc(128)` (`E -> E+1`) | Valid `(E, N)` | Valid `(E+1, N+1)` | `E` or `E+1` | If `E`: `Slot B (E+1, N+1)` wins as above; if `E+1`: `Slot A` rejected (`E < E+1`), **`Slot B (E+1, N+1)` wins** | **Available** in both outcomes (if OWC reaches `IncFail`, `PalSecStatus` flags `owc_exhausted` cleanly) |
| **6** | Steady state **after** `OWC` inc completes (`OWC == E+1`) | Old `(E, N)` | Valid `(E+1, N+1)` | **`E+1`** | `Slot A` rejected (`EpochRejected`), **`Slot B (E+1, N+1)` wins** | **Available + Cross-epoch anti-rollback active against `<= E`** |
| **7** | Attacker replays older valid `Slot A` | Replayed `(E, N)` (or `(E_same, N-1)`) | Wiped or overwritten with older slot | `E+1` (or `E` intra-epoch) | If `slot.epoch < OWC (E+1)`: **REJECTED** (`EpochRejected`); **if same epoch (`slot.epoch == OWC == E`):** **ACCEPTED** | **Rejected cross-epoch; ACCEPTED intra-epoch while OWC unchanged (`honest limit`)** |
| **8** | Both slots valid with different `(epoch, commit_seq)` | Valid `(E1, S1)` | Valid `(E2, S2)` | `hw_owc` | Filter strictly to `slot.epoch >= hw_owc` (reject `< hw_owc`), authenticate both, select maximum lexicographical `(epoch, commit_seq)` | Rejects any stale pre-epoch slot; deterministic winner (`EpochRejected` if neither `>= hw_owc`) |

### 7-Step Save & Recovery Flow (`PROPOSED DESIGN`)

1. **Serialize (C99):** `pal_checkpoint_measure` / `pal_checkpoint_save` streams `pal_sim_t` pages (`<= 126,976 B`) with plain IEEE CRC32 sanity check.
2. **Validate Bounds (Rust FFI):** Enforce `payload_len <= 126,976 B`, `commit_seq = best_valid_seq + 1`.
3. **Begin & Invalidate (`PalSecSaveBegin`):** `PID 3` derives `(K_tx, K_commit)`, invalidates inactive footer via aligned `32 B` `write_slice`s (`0xFF`), writes `64 B` Slot Header.
4. **Encrypt & Persist (`PalSecSaveChunk`):** Encrypts `<= 3,968 B` chunk in place with `Aes256GcmSiv` (`K_tx`, nonce `epoch_u32 || commit_seq_lo_32 || chunk_idx_u32`, AAD binding metadata), hashes `chunk_tag` into `Sha256`, writes `<= 4,000 B` as exact `32 B` aligned slices + reads back full chunk.
5. **Commit Tag Last (`PalSecSaveCommit`):** Seals `T_slot = SHA-256(header || chunk_tags || plain_crc32)` inside Commit Footer AAD with `Aes256GcmSiv(K_commit)`, writes `64 B` Commit Footer LAST (`32 B` x 2), then increments `APP_OWC[128]` only if `bump_epoch == 1`.
6. **Probe & Authenticate (`PalSecProbeSlots` + `PalSecRecoverBegin`):** Filters `epoch >= owc.get(128)`, checks Commit Footer `Aes256GcmSiv` tag AND re-reads/verifies every chunk `Aes256GcmSiv` tag in `PID 3`'s `4 KiB` scratch page **before** streaming plaintext to app.
7. **Reject Invalid State:** Corrupt tag, mismatched length/CRC, `< hw_owc` epoch, or unavailable collateral rejects the slot without modifying `pal_sim_t`.

---

## 6. C99 / Rust FFI Contract

### FFI & Memory Rules (`VERIFIED FROM SOURCE` headers + `PROPOSED DESIGN`)

All 17 C99 modules remain **unmodified** (`c_runtime/src/*.c`, `include/palimpsest/*.h`).

- **Core FFI Calls:** `pal_sim_config_default`, `pal_sim_config_validate`, `pal_sim_init`, `pal_sim_step`, `pal_sim_get_summary`, `pal_sim_run` (`pal_simulation.h:102-135`), `pal_metrics_summarize_tick`/`run` (`pal_metrics_summary.h:39-45`), `pal_obs_emit_tick_telemetry` (`pal_observer.h:56-62`), `pal_checkpoint_measure`/`probe`/`save`/`recover` (`pal_checkpoint.h:52-89`).
- **4 KiB Streaming `pal_hal_t` Adapter:** `XousHalCtx` holds two `4 KiB` buffers (`save_chunk[3968]` + `recover_cache[4096]`) in heap/static memory (NOT stack!), adapting C99's `32 B` `nv_write_page_fn` / `nv_read_fn` directly to `PalSecSaveChunk` / `PalSecRecoverChunk` IPC without modifying `pal_checkpoint.c` or allocating a `128 KiB` RAM copy.
- **HAL Mappings (`pal_hal.h:30-49`):** `millis_fn` -> `Ticktimer::elapsed_ms()`; `wdt_feed_fn` -> `xous::yield_slice()` (Xous WDT service `UNKNOWN`); `entropy_words_fn` -> `bao1x_hal_service::trng::Trng::get_u32()` (fail closed); `nv_*` -> `PalSec` IPC; `mem_info_fn` -> `2 MiB` SRAM / `136,576 B` C runtime / `32 KiB` thread stack / `262,144 B` NV slots; `diag_write_fn` -> Base64/SLIP observer frames over `usb-bao1x` / `log-server`.
- **Ownership & Threading:** `pal_sim_t` (`136,576 B`) lives statically in `palimpsest-xous` `.bss`. Spawn C99 execution on a dedicated worker thread (`std::thread::Builder::new().stack_size(32 * 1024)`), set `hal.set_preemption(true)` (`dabao-console/src/main.rs:17`), and park `main()` on a dummy `xous::receive_message` server (`main.rs:34-39`).

---

## 7. Resource Estimates (Zero Double-Counting Audit)

| Domain & Owner | Item | Size / Estimate | Classification | Notes |
|---|---|---|---|---|
| **App SRAM (`palimpsest-xous`)** | `pal_sim_t` static runtime state | **`136,576 B`** (`133.4 KiB`) | `VERIFIED FROM SOURCE` (`docs/m2_simulation_conformance.md:54`) | Single live instance; `.rodata` founders `< 4 KiB` |
| **App SRAM (`palimpsest-xous`)** | Simulation worker thread stack | **`32,768 B`** (`32.0 KiB`) | `PROPOSED DESIGN` | Covers `5,472 B` C chain (`docs/FINAL_RELEASE_AUDIT.md:70`) + Rust FFI |
| **App SRAM (`palimpsest-xous`)** | `XousHalCtx` (`save_chunk` + `recover_cache` + `pal_tick_metrics_t 712 B` + `pal_run_summary_t 2,368 B`) | **`~11,500 B`** (`~11.2 KiB`) | `PROPOSED DESIGN` + `VERIFIED FROM SOURCE` | Stored statically, never on stack |
| **App SRAM (`palimpsest-xous`)** | Rust `std`, main stack, `usb-bao1x` / `xns` buffers | **`UNKNOWN`** | `UNKNOWN` / `REQUIRES PHYSICAL VALIDATION` | Measure on compiled `.elf` in M3.5 |
| **Keystore SRAM (`PID 3`)** | Existing `KeyStore` + `Reram` + `SlotManager` | **`UNKNOWN`** | `UNKNOWN` | Pre-existing resident overhead |
| **Keystore SRAM (`PID 3`)** | `PalimpsestSec` delta (`PalSecContext` + 1 single `4,096 B` scratch/decrypt buffer + `Aes256GcmSiv` context) | **`~4,608 B`** (`~4.5 KiB`) | `PROPOSED DESIGN` | Avoids `132 KiB` duplicate RAM buffer in `PID 3` |
| **Kernel + 6 Resident Services SRAM** | `xous-kernel`, `ticktimer`, `keystore`, `log`, `names`, `usb-bao1x`, `hal-service` | **`UNKNOWN`** | `UNKNOWN` / `REQUIRES PHYSICAL VALIDATION` | Unmeasured (`kernel/` absent from partial clone) |
| **App XIP RRAM** | `libpalimpsest.a` (`38,032 B` `test_sim.elf .text`) + Rust `palimpsest-xous` | `38 KiB` C99 + Rust `UNKNOWN` | `VERIFIED FROM SOURCE` (C99) + `UNKNOWN` (Rust) | Budgeted inside `631,552 B` (`616.75 KiB`) non-ckpt `APP_RRAM` (`<= 0x6039_A000`) |
| **Checkpoint RRAM** | Dual `128 KiB` slots (`0x6039_A000..0x603D_A000`) | **`262,144 B`** (`256.0 KiB`) | `VERIFIED FROM SOURCE` (`pal_checkpoint.h:23`) + `PROPOSED DESIGN` | Exact `29.33%` of `893,696 B` `APP_RRAM_LEN` |

**Audit Note (`INFERRED` / `UNKNOWN`):** Quantified PALIMPSEST delta (`~185.5 KiB`) occupies `~8.8%` of `2,097,152 B` (`2 MiB`) SRAM. Total residual free SRAM under Xous + Rust `std` remains **`UNVERIFIED` / `UNKNOWN`** until M3.5 build & hardware profiling.

---

## 8. Threat Model

| # | Threat | Proposed Defense | Residual Risk & **A0 vs. A1 Hardware Boundary** |
|---|---|---|---|
| **T1** | **Malicious / Corrupted Checkpoint in RRAM** | `PID 3` authenticates Commit Footer `Aes256GcmSiv(K_commit, T_slot)` + every chunk `Aes256GcmSiv(K_tx)` tag before releasing plaintext (`PROPOSED DESIGN`) | Protected on **A1** (assuming key secrecy); on **A0**, malicious **M-mode** code can clear `SFR_RRCCR` `SECURITY_MODE`, inspect keys/`boot0`, and forge tags (`VERIFIED FROM SOURCE`) |
| **T2** | **Interrupted Write / Power Loss Mid-Save** | Dual ping-pong slots; Stage-1 invalidates target footer; Commit Footer written LAST (`PROPOSED DESIGN` + `VERIFIED FROM SOURCE`) | Old valid slot recovers cleanly; **electrical ReRAM tear durability `REQUIRES PHYSICAL VALIDATION`** |
| **T3** | **Firmware Replacement (Baochip or Foreign Third-Party)** | `boot0` checks `BOOT1_RECEIPT_SLOTS` and wipes `COLLATERAL_*` (`common.rs:362-395`); `PID 3` fails closed (`VERIFIED FROM SOURCE`) | Requires `v0.10.2+` `boot0` (`check_counter_sig()`); factory `5397e1b48` `boot0` lacks this (`m3_0_1_bootchain_compatibility.md`) |
| **T4** | **Unauthorized Userland App Reads Keys / Slots** | `Coreuser::protect()` maps `ASID != 3 -> Fw1` (`COLLATERAL_SECRET` blocked); `PID 3` binds handles & `OWC[128]` to caller PID (`VERIFIED FROM SOURCE` + `PROPOSED DESIGN`) | Enforced across user processes on A0/A1 (exact A0 `Coreuser` silicon errata `UNKNOWN`) |
| **T5** | **Collateral Unavailable / Erased (`0x03`)** | Full `96 B + 32 B` slot check (`!= 0x03, 0x00, 0xFF, checkerboard`) + `OEM_MODE != 0` fails closed (`PROPOSED DESIGN`) | App drops visibly to unsealed volatile SRAM execution (`UNSEALED_NO_COLLATERAL`) |
| **T6** | **Key Rotation / Countersigned App Upgrade** | HKDF `CTX` includes version & `BOOT1_RECEIPT_SLOTS`; same-vendor `boot1` key preserves collateral; key rotation intentionally wipes old secrets (`VERIFIED FROM SOURCE` + `PROPOSED DESIGN`) | Rotating `boot1` key wipes `COLLATERAL_SECRET` -> prior checkpoints become unrecoverable (expected trust isolation) |
| **T7** | **Replayed / Rolled-Back Checkpoints** | `APP_OWC[128]` provides **cross-epoch** rejection (`slot.epoch < hw_owc`) after `PalSecSaveCommit` (`PROPOSED DESIGN` + `VERIFIED FROM SOURCE`) | **Intra-epoch rollback** (same `epoch` while `OWC` unchanged) and **State #4 crash window** are **NOT prevented** against a raw RRAM flasher (`INFERRED`) |
| **T8** | **Compromised App Memory (`palimpsest-xous`)** | `K_ckpt_enc`, `K_ckpt_auth`, `K_pal_id`, and `COLLATERAL_SECRET` never leave `PID 3`; `PID 3` bounds-checks `4 KiB` frames without `.unwrap()` (`PROPOSED DESIGN`) | Compromised app can corrupt live `pal_sim_t` plaintext before requesting seal, **but cannot extract collateral keys or write outside `0x6039_A000..0x603D_A000`** (`INFERRED`) |

---

## 9. Implementation Roadmap (Offline M3.1 – M3.5)

*(Dabao A0 stays DISCONNECTED throughout M3.1–M3.5 until hardware upgrade blockers are cleared.)*

### M3.1 — Cryptographic Service Prototype (`services/keystore`)
- **Deliverables:** Implement `PalimpsestRootKdf` (`COLLATERAL_SECRET` `{261,262,263}` + `{264}` full-slice validation, `OEM_MODE != 0`, `HKDF::<Sha256>`) and chunked `Aes256GcmSiv` + `Sha256` Commit Footer sealing inside `services/keystore` (`#[cfg(feature = "palimpsest-sec")]`).
- **Tests:** Hosted KAT vectors (`HKDF-SHA256`, `Aes256GcmSiv` 12B nonce / 16B tag / AAD), fail-closed checks (`0x03`, `0x00`, `0xFF`, checkerboard, `OEM_MODE == 0`), key separation assertions (`K_tx != K_commit != K_pal_id`).
- **Dependencies:** Forked `xous-core` (`19bdc467`).
- **Exit Criteria:** Hosted crypto suite `100%` pass; `cargo check --target riscv32imac-unknown-xous-elf -p keystore --features board-dabao,bao1x,palimpsest-sec` exits `0` (`aes-gcm-siv` + `aes/bao1x` build verified).

### M3.2 — ReRAM Service Interface & Storage Partitioning
- **Deliverables:** Partition `APP_CKPT_START = 0x6039_A000..0x603D_A000` (`256 KiB`), register `MemoryRange` in `PID 3` `Reram`, implement exact `32 B`-aligned `write_slice` chunk wrapper + independent full-chunk readback check, and add `apps.img <= 0x6039_A000` build assertion.
- **Tests:** Execute all 6 tests **T-RRAM-1 through T-RRAM-6** (Section 4: aligned `32 B`, misaligned reject, boundary fence, past-32B fault detection, interrupted multi-page tear, recovery from incomplete inactive slot).
- **Dependencies:** M3.1; resolution of `xous-kernel` `map_memory` permission for `0x6039_A000..0x603D_A000`.
- **Exit Criteria:** `6/6` RRAM workaround & fault tests pass cleanly.

### M3.3 — Trusted IPC & Checkpoint Authentication / Recovery Protocol
- **Deliverables:** Add `PalSecInit..PalSecAuthObserverTag` (`2048..2057`) in `libs/keystore-api` & `services/keystore` with fixed `<= 4,096 B` buffers, zero `.unwrap()`, caller PID locking, `APP_OWC[128]` guard against untrusted callers, and 2-pass authenticated recovery (`PalSecRecoverBegin` verifies all tags before `PalSecRecoverChunk`).
- **Tests:** Hosted IPC matrix covering: all 8 power-loss/replay scenarios (Table in Section 5), malformed framing DoS checks (zero panics), `EpochRejected` vs intra-epoch documented bounds, and zero key leakage across IPC buffers.
- **Dependencies:** M3.1, M3.2.
- **Exit Criteria:** Full fault, replay & fuzz-boundary IPC matrix passes deterministically.

### M3.4 — C99 / Rust FFI Integration (`palimpsest-xous` Crate)
- **Deliverables:** Create `palimpsest/xous_app/` compiling `c_runtime/src/*.c` unchanged via `riscv-none-elf-gcc` (`-std=c99 -Os -ffreestanding -fno-tree-loop-distribute-patterns`), `XousHalCtx` `4 KiB` streaming adapter, `32 KiB` worker thread, and Base64/SLIP observer framing.
- **Tests:** Differential save/recover/resume conformance over FFI against M2.1.4 seed trajectories verifying bit-exact `rng.state` and metrics parity (`max_population <= 64`).
- **Dependencies:** M3.3, unmodified `palimpsest/c_runtime`.
- **Exit Criteria:** Zero C source changes; bit-exact save/recover trajectory parity passes.

### M3.5 — Xous Image Build & Offline Emulator Validation
- **Deliverables:** Integrate `palimpsest-xous` into `cargo xtask dabao`, fix `create_detached_image()` (`xtask/src/builder.rs:1597`), verify `apps.img` end `<= 0x6039_A000` (with optional PQ trailer margin) and measure total SRAM `.bss`/`.data` across kernel + 6 services + app.
- **Tests:** Clean `cargo xtask dabao` build (`apps.img`, `xous.img`, `loader.bin`), section/SRAM budget audit `< 2 MiB`, and hosted/emulator Xous IPC smoke execution where supported.
- **Dependencies:** M3.1–M3.4; **hardware deployment remains blocked on M3.0.1 `boot0` Question #1**.
- **Exit Criteria:** Reproducible offline Dabao image within verified RRAM/SRAM bounds.

---

## 10. Unresolved Upstream Dependencies & Maintainer Questions

1. **`v0.10.0-61-g5397e1b48` -> `v0.10.2+` `boot0` Upgrade Path (`UNKNOWN` / HARDWARE BLOCKER, M3.0.1):** Safe `boot0` update path (`bao1`-signed `v0.10.2+` `boot0` vs `--loader-feature boot0` on A0) before any hardware flash.
2. **`xous-kernel` RRAM Mapping Permission (`UNKNOWN` / `UNRESOLVED`):** Can `PID 3` (`keystore`) map `[0x6039_A000 .. 0x603D_A000)` with `xous::syscall::map_memory(..., R | W)` cleanly inside `xous-kernel` (absent from partial clone), or does `xous-kernel` disallow writable mappings in `APP_RRAM`?
3. **Caller PID Extraction & `APP_OWC[128]` Gating (`UNKNOWN` / `UNRESOLVED`):** Exact `xous::MessageEnvelope` sender PID verification API in `xous 0.9.71` (`xous-rs` crate absent from local partial clone) to isolate `PalContextHandle` and guard `APP_OWC[128]`.
4. **`aes-gcm-siv` + `aes/bao1x` Compile Check on `board-dabao` (`UNVERIFIED`):** Confirm `cargo check --target riscv32imac-unknown-xous-elf -p keystore --features board-dabao,bao1x,palimpsest-sec` compiles and measures stack usage cleanly.
5. **Dabao Free SRAM, Default Thread Stack & Detached Image Signing (`UNKNOWN` / `VERIFIED` tooling quirk):** Exact kernel + 6-service SRAM usage, `std::thread` default stack size on `riscv32imac-unknown-xous-elf`, and `xtask/src/builder.rs:1569-1597` (`app-presign.img` return + omitted PQ args).
6. **Silicon Behavior (`REQUIRES PHYSICAL VALIDATION`):** `Reram::write_slice` IRQ timing/coherency, physical TRNG health, watchdog availability, `APP_OWC` endurance, and RRAM power-loss electrical behavior.

---

## 11. M3.0.4 Verification & Correction Changelog

### Confirmed Corrections Applied
1. **`APP_RRAM` Partition Arithmetic (`Section 4`):** Confirmed from `libs/bao1x-api/src/offsets/dabao.rs:25-27`, `signatures.rs:6`, `common.rs:16`, and `acram.rs:20, 25` that `APP_RRAM_LEN` is **`0xD_A300` (`893,696 B` = `0xD_A000 + SIGBLOCK_LEN 0x300`)**, NOT `0xD_A000` (`892,928 B`). Therefore `0x602F_FD00 + 0xD_A300 = 0x603D_A000` exact end-exclusive (`ONEWAY_START`), so `0x6039_A000..0x603D_A000` does not exceed `APP_RRAM`. Added explicit note on `SIGBLOCK_LEN` / PQ trailer margin.
2. **Collateral Slot Indexing & Full-Secret Check (`Section 1` & `Section 2`):** Corrected ambiguous slot-range references in M3.0.3 (`lines 47, 83`) to match Rust half-open `Range` semantics: `COLLATERAL_SECRET = DataRange(261..264)` covers **3 slots `{261, 262, 263}` (`96 B`)**, `COLLATERAL_PUBLIC = Data(264)` covers **slot `{264}` (`32 B`)**, and `COLLATERAL_ERASURE_ALIAS = DataRange(261..265)` covers **4 slots `{261..=264}` (`128 B`)**. Documented `OEM_MODE` polarity (`OWC 86 != 0`), raw `32 B` `UUID`/`CP_ID` formats, `ERASE_VALUE = 0x03`, and full 4-slot validation (`0x03`/`0x00`/`0xFF`/checkerboard).
3. **HMAC Discrepancy Resolved (`Section 2`, `Section 3`, `Section 5`, `Section 9`):** Removed the separate `HMAC-SHA256` requirement cleanly (`services/keystore/Cargo.toml` omits `hmac`; `slh-dsa-bao1x` uses incompatible `hmac 0.13` / `digest 0.11`). Replaced whole-slot `HMAC-SHA256` and observer MAC with **`Aes256GcmSiv` AEAD over `Sha256` transcript (`K_ckpt_auth -> K_commit`)**, using solely unconditional crates already in `services/keystore/Cargo.toml`.
4. **Anti-Rollback Protocol Corrected (`Section 5`):** Explicitly rejected the implication that `APP_OWC[128]` prevents all checkpoint rollbacks. Documented `APP_OWC` global scope, `ONEWAY_MAX_VALUE = 10_000`, stock open `IncOneWayCounter` exposure (`server.rs:134`), the 8-state fault/replay matrix, and the exact trade-off: protocol delivers **coarse cross-epoch rollback resistance only after OWC increment completes**, while intra-epoch / State #4 replays remain possible without atomic RRAM+OWC hardware coupling.
5. **RRAM `write_slice` Workaround Audited (`Section 4`):** Documented Bug A (`rram.rs:340`, ragged end reads `offset` instead of `cur_offset`) and Bug B (`rram.rs:369-373`, readback verifies only `32 B`), specified the `32 B`-aligned `32 B` single-write contract + independent full-chunk verify, flagged unproven `std`-mode IRQ timing / `cache_flush` assumptions, and added the 6-case offline test matrix (**T-RRAM-1..T-RRAM-6**).

### Claims Downgraded from Stronger M3.0.3 Wording
- **PID 3 mapping of `0x6039_A000..0x603D_A000`:** Downgraded from `PROPOSED DESIGN` assumption to **`UNRESOLVED`** (`xous-kernel` `map_memory` policy unverified from absent `kernel/` crate) + `REQUIRES PHYSICAL VALIDATION`.
- **`Aes256GcmSiv` availability on `board-dabao`:** Clarified that while the crate is unconditional in `services/keystore/Cargo.toml:49-52` (`0.11.1`, `alloc`, `aes`), target compilation on `board-dabao` (`aes/bao1x`) is **`UNVERIFIED`** until M3.1 runs `cargo check`.
- **`32 B` RRAM workaround safety & async IRQ semantics:** Downgraded from assumed safe to **`PROPOSED DESIGN` / `UNVERIFIED` / `REQUIRES PHYSICAL VALIDATION`** (`write_u32_aligned` `EV_SOFT` ordering, `cache_flush()` placement on retries).
- **Per-checkpoint / universal anti-rollback & caller PID isolation:** Downgraded from broad anti-rollback framing to **coarse cross-epoch-only (`APP_OWC[128]`)** and caller-PID binding syntax marked **`UNKNOWN` / `UNRESOLVED`**.

### Authoritative Source References Verified in M3.0.4
- `libs/bao1x-api/src/offsets/dabao.rs:25-27`, `common.rs:16, 276, 312, 332, 345, 382-401`, `offsets.rs:83, 92, 300, 339`
- `libs/bao1x-api/src/signatures.rs:6, 18`, `libs/bao1x-api/src/checks/owc.rs:22-24, 69`, `pubkeys/mod.rs:108-113`
- `libs/bao1x-hal/src/lib.rs:72`, `acram.rs:20-31, 173-190, 316-357, 450-452`, `rram.rs:13, 21-36, 72-95, 120-165, 231-260, 288-401`, `sigcheck.rs:681-721`
- `bao1x-boot/boot1/src/main.rs:479-549`, `audit.rs:46-92, 180`, `repl.rs:242-280, 910`, `slots.rs:20-87`
- `bao1x-boot/slh-dsa-bao1x/Cargo.toml:23-24`, `tools/src/bin/xous-create-detached-app.rs:51-57`, `xtask/src/builder.rs:1530-1598`
- `services/keystore/Cargo.toml:34, 38, 49-65, 87, 139-146`, `Cargo.lock:22-66, 3482-3506, 6263-6268`, `services/keystore/src/main.rs:24-25`, `baosec/server.rs:14-60, 129-165`, `baosec/store.rs:4, 145-315, 552-617`
- `c_runtime/include/palimpsest/pal_checkpoint.h:20-25, 52-89`, `pal_hal.h:20-49`, `c_runtime/src/pal_checkpoint.c:24-80`

### Implementation Blockers Before M3.1–M3.5 / Hardware
1. **Hardware Blocker:** `v0.10.0-61-g5397e1b48` `boot0` upgrade safety guidance (`m3_0_1_bootchain_compatibility.md` Question #1).
2. **Offline M3.1–M3.2 Gate:** Full `xous-core` checkout verification (`kernel/` `map_memory` policy for `0x6039_A000..0x603D_A000`, `xous-rs` `MessageEnvelope` sender PID API, and `cargo check` for `keystore --features board-dabao,bao1x,palimpsest-sec`).
