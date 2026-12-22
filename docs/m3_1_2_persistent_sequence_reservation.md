# PALIMPSEST M3.1.2 — Persistent Sequence Reservation and Crash-Recovery Protocol

**Status:** Protocol Design & Offline Crash-Injection Verification Complete (`Dabao A0` DISCONNECTED; zero `COM6`, physical hardware, RRAM, SDK, or `c_runtime` changes)  
**Date:** 2026-12-23  
**Offline Model & Tests:** [src/crash_model.rs](../experiments/m3_1_crypto_probe/src/crash_model.rs), [tests/crash_recovery.rs](../experiments/m3_1_crypto_probe/tests/crash_recovery.rs)  
**Prerequisites:** [m3_1_1_nonce_and_protocol_hardening.md](m3_1_1_nonce_and_protocol_hardening.md), [m3_0_3_trusted_security_architecture.md](m3_0_3_trusted_security_architecture.md)  
**Nonce-Reuse Verdict:** **`CONDITIONALLY RESOLVED`** *(Eliminated across restarts, aborts, and crash points under explicit `PID 3` storage, `32 B` alignment, and readback-before-encrypt assumptions; conditional on physical RRAM write semantics and M3.2/M3.3 Xous `PID 3` integration.)*

---

## 1. Audit of M3.1.1 Sequence Lifecycle

Inspecting [src/lib.rs](../experiments/m3_1_crypto_probe/src/lib.rs), [tests/crypto_vectors.rs](../experiments/m3_1_crypto_probe/tests/crypto_vectors.rs), and [m3_0_3_trusted_security_architecture.md](m3_0_3_trusted_security_architecture.md):

| Lifecycle Event | Exact Behavior in M3.1.1 Prototype | Restart Survival (`Dabao` Power Cut) |
|---|---|---|
| **When sequence is allocated** | `PalSecSession::begin_commit` computes `last_issued_seq + 1` (or validates caller `seq > last_issued_seq`), bounded `1..=u32::MAX`. | Volatile SRAM only (`PalSecSession` field). Lost on process restart. |
| **When permanently consumed** | `self.last_issued_seq = commit_seq` executes inside `begin_commit` right before returning, **prior** to chunk encryption (`seal_next_chunk`). | Consumed only for current process lifetime; volatile loss reverts next boot to committed checkpoints. |
| **When encryption first uses its nonce** | First call to `seal_next_chunk(0, ...)` -> `seal_chunk_in_place(&tx.subkeys.k_tx, &meta, buf)`. | Same `(epoch, commit_seq, slot_idx, 0)` encrypted chunks may already be in RRAM (`State #2/#3`). |
| **What survives process restart** | Only dual checkpoint slots (`0x6039_A000..0x603D_A000`), `APP_OWC[128]`, and collateral slots. No reservation log existed in M3.1.1. | Without durable pre-encryption state, torn saves leave only the prior committed slot visible. |
| **What persisted before Commit Footer (M3.0.4 §5)** | Target footer invalidation (`0xFF`), `64 B` Slot Header, and chunk pages (`<= 3,968 B + 32 B`). | Commit Footer (`64 B`) is written **last**, so torn chunks remain unauthenticated (`Corrupt`). |
| **Can aborted sequences be reused?** | **No** within a live `PalSecSession` (`abort_commit()` leaves `last_issued_seq` incremented). **Yes** across crash/reboot under M3.0.4's `best_valid_seq + 1` rule if power died after chunk 0 encryption but before Commit Footer. | Re-using `best_valid_seq + 1` onto the same `target_slot` repeats `(epoch, seq, slot, chunk)`! |

---

## 2. Evaluation of Three Sequence Reservation Strategies

| Criterion | Strategy A: **Dual-Slot Durable `32 B` Reservation Before Encryption** | Strategy B: **Scanning Incomplete Checkpoint Headers on Recovery** | Strategy C: **Pre-Encryption Hardware `APP_OWC[128]` Increment** |
|---|---|---|---|
| **Crash before encryption** | `Res_alt` holds durable `RESERVED(E, S)`; restart advances floor to `S` and allocates `S+1` (zero OWC burn). | Header not written until save starts; if torn before chunks, header may be corrupt/unreadable. | `OWC` burned even before any write starts; if power cuts mid-chunk, reboot sees `OWC == E+1`! |
| **Torn-write behavior** | Dual alternating `32 B` slots (`ResSlot 0/1`) isolate tears to `Res_alt`; `Res_cur` stays valid. Any torn reservation triggers fail-closed **`RecoveryRequired`** rather than dropping sequence `S`. | Torn `64 B` header cannot carry a `K_commit` transcript (payload isn't encrypted yet). Either trusts unauthenticated bytes (**fails Invariant #4**) or ignores corrupt header and reuses `S` (**fails Invariants #3 & #5**). | `OWC` is hardware-monotonic (`acram.rs:173-190`), **but** if `OWC` becomes `E+1` before `Slot B(E+1)` commits, backup `Slot A(E)` fails `epoch >= hw_owc` -> **total data loss / availability failure!** |
| **Replay resistance & trust boundaries** | `32 B` reservation is `AES-256-GCM-SIV` authenticated (`K_res`). Replay of older `Res` below committed `Ckpt` triggers `max_ckpt > res_seq` anomaly (`RecoveryRequired`). Rollback still governed separately by `APP_OWC`. | Unauthenticated headers allow flash/corruption DoS (`seq = u32::MAX` exhausts epoch). Even with MAC on header, overwrites inactive slot without dual-record rollback parity check. | Conflates nonce allocation with hardware anti-rollback (`APP_OWC` global array), violating Invariant #6 and reproducing M3.0.4 Order Y availability bug. |
| **Storage & endurance cost** | **`64 B` total (`2 x 32 B` ping-pong pages)** inside `PID 3` non-XIP RRAM; wear easily mitigated with ring extension if needed later. Supports **`2^32 - 1` saves/epoch**. | Zero extra space outside checkpoint slots, `<= 64 B` header already present. | **Catastrophic wear limit:** `ONEWAY_MAX_VALUE = 10,000` (`acram.rs:27-28`) caps total lifetime device checkpoints at **`<= 10,000` saves total**, hitting permanent `IncFail` lockout! |
| **Recovery availability** | Backup committed checkpoint slot stays **100% readable & intact** across crashes before, during, and after reservation or payload write. | Backup slot stays readable, but sequence continuity is broken on header tear. | Breaks backup slot availability (`Slot A < hw_owc`) whenever crash occurs between pre-save OWC bump and Commit Footer. |

**Selected Strategy:** **Strategy A (Dual-Slot `32 B` Authenticated Pre-Encryption Reservation + Fail-Closed `RecoveryRequired` + Order X Explicit Epoch Resolution)**.  
Strategy A preserves `4,294,967,295` saves per epoch, reserves `10,000` `APP_OWC[128]` transitions solely for epoch boundaries and torn-reservation recovery, separates authentication (`AES-256-GCM-SIV`) from cross-epoch anti-rollback (`APP_OWC`), and leaves zero ambiguity if a reservation page tears.

---

## 3. Preferred Persistent State Machine & Protocol Specification

### State Machine (`ProtocolState` in [src/crash_model.rs](../experiments/m3_1_crypto_probe/src/crash_model.rs))

```text
                boot_from_nv() [corrupt Res / anomaly / max_ckpt > res_seq]
   ┌──────────────────────────────────────────────────────────────────────┐
   ▼                                                                      │
┌──────────────────┐   resolve_via_epoch_advance()   ┌───────────────┐    │
│ RecoveryRequired │ ───────────────────────────────►│   Available   │◄───┘
│  (Fail-Closed)   │   [inc OWC + write EpochFence]  │ (seq = floor) │
└──────────────────┘                                 └───────┬───────┘
        ▲                                                    │
        │ ResSlot torn / readback fail                       │ begin_save():
        │                                                    │ write + verify Res_alt(Reserved, E, S)
        │                                                    ▼
┌──────────────────┐                                 ┌───────────────┐
│     Aborted      │◄── in-session error / abort ────│   Reserved    │
│  (seq S burned)  │                                 │ (S durable)   │
└──────────────────┘                                 └───────┬───────┘
                                                             │
                                                             │ invalidate target footer + header,
                                                             │ derive K_tx/K_commit
                                                             ▼
┌──────────────────┐    write CommitFooter LAST      ┌───────────────┐
│    Committed     │◄────────────────────────────────│  Encrypting   │
│ (seq S durable)  │                                 │ (chunks 0..N) │
└──────────────────┘                                 └───────────────┘
```

### Exact Persistent Reservation Record (`32 B` = Single RRAM Write Unit)

- **Location:** Two alternating `32 B` reservation slots (`ResSlot 0`, `ResSlot 1`; `64 B` total in `PID 3`-exclusive RRAM). Writes **always** target the alternate slot (`1 - latest_valid_idx`), never overwriting the sole intact reservation.
- **Layout (`32 B` little-endian):**
  - `[0..2]`: `magic_ver` (`0x5232` = `"R2"`)
  - `[2]`: `target_slot` (`0 | 1`)
  - `[3]`: `kind` (`1 = Reserved`, `2 = Committed`, `3 = Aborted`, `4 = EpochFence`)
  - `[4..8]`: `epoch` (`u32`)
  - `[8..16]`: `commit_seq` (`u64`, `1..=u32::MAX` for save reservations; `0` strictly for `EpochFence`)
  - `[16..32]`: `16 B` `AES-256-GCM-SIV` empty-plaintext tag
- **Dedicated Key & Nonce Separation:**
  - Key: `K_res = HKDF-Expand(keys.ckpt_auth, "gcm-siv-resv-v1|" || epoch_le32, 32)` (domain-separated from `K_tx` `"gcm-siv-chunk-v1|"` and `K_commit` `"gcm-siv-commit-v1|"`).
  - Nonce (`12 B`): `epoch_le32 [0..4] || commit_seq_lo_le32 [4..8] || res_slot_idx [8] || kind [9] || b"RS" [10..12]` (domain `[11] == b'S'`, disjoint from chunk `0x01` and commit `b'T'`).
  - AAD (`16 B`): raw header bytes `[0..16]`.

### Exact Answers to Protocol Crash & Recovery Questions

1. **When is a sequence considered consumed?**  
   At the exact instant `write(Res_alt)` + readback verification of `ReservationKind::Reserved(E, S)` succeeds — **before** `derive_commit_subkeys` or `seal_chunk_in_place` is called.
2. **Power fails immediately after reservation (`CrashPoint::AfterReservation`)?**  
   Backup committed slot stays intact and is recovered (`epoch >= hw_owc`). `Res_alt` authenticates cleanly with `S`, so `last_consumed_seq = S`. Next save uses `S+1` with zero OWC increment.
3. **Reservation metadata is torn (`CrashPoint::DuringReservationWrite`)?**  
   `Res_alt` is non-erased and fails `AES-256-GCM-SIV` verification. `boot_from_nv` **cannot tell** whether `S` was encrypted before power failed -> enters **`RecoveryRequired`** (blocks saves in `E`; intact backup checkpoint stays readable). Explicit `resolve_via_epoch_advance` increments `APP_OWC[128]` (`E -> E+1`), overwrites the torn `ResSlot` with authenticated `EpochFence(E+1, seq=0)`, and returns cleanly to `Available` under fresh keys `(K_res(E+1), K_tx(E+1), K_commit(E+1))`.
4. **Checkpoint footer is missing / torn?**  
   Slot fails `decode_commit_footer` (`Corrupt` / `AuthFailed`), backup alternate slot recovers cleanly, and `ResSlot` still preserves consumed `S` -> next save gets `S+1`.
5. **Both slots contain valid checkpoints?**  
   Filter slots to `hdr.epoch >= hw_owc` (`EpochRejected` otherwise), verify Commit Footer `K_commit` tag **and** every chunk's `K_tx` tag in `PID 3` scratch, and select maximum lexicographical `(epoch, commit_seq)`.
6. **Can recovery allocate an already-used sequence?**  
   **No under the stated storage assumptions:** `boot_from_nv` sets `last_consumed_seq = max_valid_res_seq_in_epoch`, fails closed into `RecoveryRequired` if ANY slot is torn, if `max_ckpt_in_epoch > res_seq`, or if `ResSlots` are erased while a valid checkpoint exists. Recovery itself is read-only.
7. **How does epoch transition interact with reservation?**  
   `resolve_via_epoch_advance` increments hardware `APP_OWC[128]` (`E -> E+1`) first, then writes authenticated `EpochFence(E+1, seq=0)` into any corrupt (or alternate) `ResSlot` so old epoch `E` tears cannot re-trigger `RecoveryRequired` on subsequent boots, resetting sequence safely at `0` in `E+1`. *(Note: on real RRAM, `write_32b` atomicity IS NOT assumed; if `EpochFence` itself tears, next boot catches `Corrupt` and remains in `RecoveryRequired`.)*

---

## 4. Offline Crash-Injection Model & Test Coverage

Implemented in pure `#![no_std]` Rust (`src/crash_model.rs`) modeling non-atomic `SimulatedNvDevice` byte-cut tears (`write_32b_torn`), hardware `APP_OWC[128]`, and a test-harness `NonceOracle` verifying **strict global uniqueness of every `(epoch, commit_seq)` passed to encryption across all crashes and restarts**:

### Commands & Results (`MEASURED`)

- `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --no-default-features` -> **Exit `0`**:
  - `tests/crash_recovery.rs`: **`6 passed; 0 failed`**
  - `tests/crypto_vectors.rs`: **`11 passed; 0 failed`** (all M3.1.0 + M3.1.1 tests preserved)
- `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --features with-alloc` -> **Exit `0`**:
  - `tests/crash_recovery.rs`: **`6 passed; 0 failed`**
  - `tests/crypto_vectors.rs`: **`11 passed; 0 failed`**
- `cargo check --offline --target riscv32imac-unknown-none-elf` (`--no-default-features --lib`, `--features with-alloc --lib`, `--no-default-features --bin rv32_size_probe`) -> **Exit `0`** (zero compiler warnings in project code)
- `python experiments/m3_1_crypto_probe/verify_vectors.py` -> **Exit `0`** (independent OpenSSL reference vectors verified unchanged)

### Crash-Injection Matrix Verified ([tests/crash_recovery.rs](../experiments/m3_1_crypto_probe/tests/crash_recovery.rs))

| Test Scenario | Faults / Conditions Injected | Verified Outcome & Oracle Check |
|---|---|---|
| `crash_before_and_after_reservation_preserve_uniqueness_and_backup` | `BeforeReservation`, `AfterReservation` | `BeforeReservation` reuses cleanly (0 used); `AfterReservation` burns `seq=3` across reboot (`seq=4` issued next, `hw_owc` unchanged) |
| `crash_during_reservation_enters_fail_closed_recovery_and_advances_epoch` | `DuringReservationWrite { byte_cut: 1, 15, 16, 31 }` | Always enters `RecoveryRequired`, blocks saves, preserves Slot 0 recovery, resolves via `EpochFence(E+1)` + `OWC++`, `0` oracle collisions |
| `crash_during_payload_after_payload_and_during_footer_never_reuse_nonce` | `DuringFooterInvalidation`, `DuringHeaderWrite`, `DuringChunkWrite(0/1)`, `AfterPayloadWrite`, `DuringCommitFooterWrite` | Incomplete Slot 1 always rejected (`scratch` wiped); Slot 0 recovered; `last_consumed_seq` monotonically advances (`1 -> 8`) with `0` collisions |
| `crash_after_commit_footer_and_during_recovery_are_safe` | `AfterCommitFooter`, repeated `DuringRecoveryRead` | Recovery read-only & idempotent; committed Slot 1 recovered (`seq=2`); next save uses `seq=3` |
| `corrupted_reservations_and_torn_recovery_fence_fail_closed` | Bit-flip in `tag`/`seq`, wiped `ResSlots` + valid ckpt, both `ResSlots` corrupt, `DuringRecoveryEpochFence` | All enter/stay in `RecoveryRequired` fail-closed; valid resolution advances cleanly once untorn |
| `replay_handling_dual_valid_slots_and_repeated_restart_stress` | Both slots valid `(1,1)` vs `(1,2)`; intra-epoch replay w/ `Res=2`; `Res` rollback downgrade (`res=1 < ckpt=2`); cross-epoch `EpochRejected`; 25-cycle mixed crash/restart stress | `max_ckpt` selected cleanly; `Res` rollback enters `RecoveryRequired`; cross-epoch rejected (`scratch` wiped); `0` collisions across 25-cycle stress loop |

---

## 5. Security Invariants Audit

1. **Sequence consumed before nonce use:** `Res_alt` write + readback completes before `derive_commit_subkeys` and `seal_chunk_in_place` (`VERIFIED`).
2. **No sequence reuse within key/epoch domain:** Enforced by `NonceOracle` across all crashes, restarts, aborts, and 25-cycle stress loop (`VERIFIED` in software model).
3. **Torn reservation never becomes unused:** Treated unconditionally as `RecoveryRequired` requiring explicit epoch increment (`VERIFIED`).
4. **Recovery never trusts unverified metadata:** Every valid checkpoint requires `CommitHeaderMetadata` transcript + `K_commit` tag + per-chunk `K_tx` tags before acceptance; incomplete headers are ignored (`VERIFIED`).
5. **Corrupted reservation fails closed:** Any corruption, rollback anomaly (`ckpt > res`), or empty reservation alongside existing checkpoint forces `RecoveryRequired` (`VERIFIED`).
6. **Authentication vs rollback separation:** `AES-256-GCM-SIV` authenticates integrity/confidentiality independently of `APP_OWC[128]` epoch policy, demonstrated cleanly by intra-epoch fallback + cross-epoch `EpochRejected` separation (`VERIFIED`).

---

## 6. Protocol Assumptions, Hardware Dependencies, and Honest Status

### Assumptions Required by the Model
1. **Isolated `PID 3` NV Ownership:** Unprivileged apps (`ASID > 3`) cannot overwrite `ResSlot 0/1`, checkpoint slots, or `APP_OWC[128]` (requires M3.0.4 PID scoping).
2. **Aligned `32 B` Writes + Independent Readback:** Every reservation write must issue one `32 B`-aligned `write_slice` followed by a full `32 B` readback verify to avoid `rram.rs` Bug A / Bug B.
3. **Bounded `APP_OWC` Wear Budget:** Torn reservation recovery increments `APP_OWC[128]` (max `10,000` lifetimes). No automatic infinite retry loop without host/operator visibility is permitted.

### Remaining Hardware Dependencies (`UNRESOLVED` / `REQUIRES PHYSICAL VALIDATION`)
- `xous-kernel` permission for `PID 3` writable `map_memory` in `0x6039_A000..0x603D_A000`.
- Physical RRAM bit/word disturbance patterns under brownout/power-cut vs byte-prefix tear model.
- RRAM cell endurance across frequent `ResSlot` writes (may later expand `ResSlot 0/1` to a tiny `4 KiB` log ring within existing headroom using the same protocol).
- Physical Dabao `boot0` (`v0.10.0-61-g5397e1b48`) upgrade clearance before flashing.

> **Disclaimer:** Do **NOT** extrapolate Rust software crash-model tests as proof of physical Baochip silicon persistence. Silicon validation requires M3.2–M3.5 integration and authorized hardware testing after boot0 clearance.
