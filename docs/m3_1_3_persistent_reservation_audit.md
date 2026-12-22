# PALIMPSEST M3.1.3 — Persistent Reservation Protocol Audit

**Status:** Independent Protocol & Crash-Model Audit Complete (`Dabao A0` DISCONNECTED; zero `COM6`, physical hardware, firmware, SDK, or `c_runtime` modifications)  
**Date:** 2026-12-23  
**Audited Code & Tests:** [src/crash_model.rs](../experiments/m3_1_crypto_probe/src/crash_model.rs), [tests/crash_recovery.rs](../experiments/m3_1_crypto_probe/tests/crash_recovery.rs)  
**Predecessor:** [m3_1_2_persistent_sequence_reservation.md](m3_1_2_persistent_sequence_reservation.md)  
**Final Nonce-Safety Verdict:** **`CONDITIONALLY RESOLVED`** *(Protocol invariants tightened and verified across an independent 3-domain nonce ledger; unconditional resolution awaits physical Xous `PID 3` RRAM integration and silicon validation.)*

---

## 1. Reservation-Record Nonce Audit & Three-Domain Ledger

Inspecting `seal_reservation_record_with_nonce`, `decode_reservation_slot`, `derive_res_key`, `reservation_nonce`, and `reservation_aad` in [src/crash_model.rs](../experiments/m3_1_crypto_probe/src/crash_model.rs):

### Cryptographic Binding Properties (`VERIFIED FROM SOURCE`)

- **Reservation Key Derivation:** `K_res = HKDF-Expand(keys.ckpt_auth, "gcm-siv-resv-v1|" || epoch_le32, 32)`.
  - Strictly bound to `epoch` (rotates on every OWC transition) and domain-separated from chunk subkeys (`"gcm-siv-chunk-v1|"`) and commit-footer subkeys (`"gcm-siv-commit-v1|"`).
- **Reservation Nonce (`12 B`):** `epoch_le32 [0..4] || commit_seq_lo_le32 [4..8] || res_slot_idx [8] || kind [9] || b"RS" [10..12]`.
  - **Slot Identity Authenticated:** `res_slot_idx` (`0 | 1`) is bound in `nonce[8]`. Moving an authentic record from `ResSlot 0` to `ResSlot 1` (slot transposition) fails `AES-256-GCM-SIV` tag verification (`verified` by `three_domain_nonce_ledger_and_slot_binding_audit`).
  - **Alternating Slot Uniqueness:** Every `Reserved` (`kind = 1`) increments `commit_seq` monotonically before sealing; every `EpochFence` (`kind = 4`, `commit_seq = 0`) uses an already-incremented `hw_owc` epoch (`new_epoch > old_epoch`) and distinct `kind = 4`, so failed/restarted `EpochFence` retries never reuse a `(K_res, nonce)`.
  - **Cross-Domain Wire Separation:** Global `12 B` nonces are mutually disjoint on byte `[11]` / `[9..12]`:
    - Reservation records: `[10..12] = b"RS"` (`[11] == 0x53`)
    - Chunk payloads: `[11] = 0x01`
    - Commit metadata: `[9..12] = b"CMT"` (`[11] == 0x54`)

### Three-Domain Nonce Ledger Verification (`MEASURED`)

`three_domain_nonce_ledger_and_slot_binding_audit` instruments `resolve_via_epoch_advance_with_ledger` and `save_checkpoint_with_ledger` to log every `(KeyDomain, epoch, [u8; 12])` emitted across normal commits, chunk tears, torn reservations, commit-footer tears, post-reservation restarts, and `EpochFence` recoveries:
- **Per-domain uniqueness (`Reservation`, `Chunk`, `CommitMetadata`):** **`0` collisions**.
- **Global raw 12-byte wire uniqueness across all 3 domains combined:** **`0` collisions**.

---

## 2. Audit Fixes Applied to M3.1.2 Protocol (`VERIFIED`)

Three concrete gaps identified during independent audit of `boot_from_nv` in [src/crash_model.rs](../experiments/m3_1_crypto_probe/src/crash_model.rs) were corrected and regression-tested:

1. **Fixed — OWC Ahead of Both Valid Reservations Replay Hole (`Audit Rule B`):**
   - *Previous M3.1.2 Bug:* When `best_res` had `rec.epoch < nv.hw_owc` and no checkpoint existed yet in `hw_owc`, old `boot_from_nv` fell back to `last_seq = 0` (`Available`). If an attacker replayed both `ResSlot 0/1` back to an expired epoch snapshot after saves occurred in `hw_owc`, the protocol could reset `seq = 1` in `hw_owc` and reuse nonces!
   - *Fix:* Whenever `best_res` exists and `rec.epoch != nv.hw_owc` (`< hw_owc` OR `> hw_owc`), `boot_from_nv` now **fails closed into `ProtocolState::RecoveryRequired`**. Only genuinely empty blank storage (both `ResSlot 0/1 == 0x03` and zero checkpoint bytes present) initializes cleanly as fresh.
2. **Fixed — Pairwise Valid Reservation Disagreement Checks (`Audit Rule A`):**
   - When both `ResSlot 0` and `ResSlot 1` are valid in `hw_owc`, alternating ping-pong writes guarantee `max.commit_seq - min.commit_seq == 1`. Cloned identical `(epoch, seq)` slots (`diff == 0`) or backward-replayed same-epoch slots (`diff >= 2`) now **fail closed into `RecoveryRequired`**.
   - When one valid slot holds `E_old < hw_owc` and the other holds `hw_owc`, `hw_owc`'s record MUST have `commit_seq == 0` (`EpochFence`), because the first save (`seq = 1`) always overwrites the expired slot; any `seq > 0` alongside an expired slot detects rollback tampering and enters `RecoveryRequired`.
3. **Fixed — Wiped Reservation Detection Against Torn Checkpoints:**
   - `boot_from_nv` checks `any_ckpt_non_erased` (not only intact committed checkpoints) so wiping `ResSlot 0/1` while torn/uncommitted checkpoint headers exist fails closed into `RecoveryRequired`.

---

## 3. Persistent Write Semantics: Verified vs. Assumed

Examining `dabao-sdk/src/bao1x/hardware_rram/rram.c` (`lines 8–170`), `rram.h` (`lines 5–46`), and upstream Xous `libs/bao1x-hal/src/rram.rs` findings (`m3_0_3_trusted_security_architecture.md:197–205`):

| Property | Source-Verified Behavior (`VERIFIED FROM SOURCE`) | Physical Assumption / Unverified Gap (`INFERRED` / `REQUIRES PHYSICAL VALIDATION`) |
|---|---|---|
| **Physical write granularity** | Controller stages **`32 B`** (`4 x 64-bit` words) to `page_addr`, switches `RRC_CR` (`0xFC00 -> 0xFC02`), writes `0x5200` (`RRC_LOAD_BUFFER`) then `0x9528` (`RRC_WRITE_BUFFER`), returns to `0xFC00` (`rram.c:8-15, 92-120`). | Physical hardware does **NOT** guarantee atomic all-or-nothing `32 B` persistence under power failure mid-program; power loss during `0x9528` can yield partial, old, or weak/disturbed bits. |
| **Interrupt hazard** | `rram.c:17-22` explicitly warns RRC commits to the *last touched ReRAM address*; baremetal masks `mstatus.MIE`; Xous `std` uses `EV_SOFT` / `rram_handler` (`rram.rs:94, 234`). | In Xous `PID 3`, whether `Reram::write_slice` IRQ completion & `cache_flush()` order guarantee write visibility under heavy scheduling load is **`UNVERIFIED`**. |
| **Upstream `write_slice` bugs** | Xous `std` `rram.rs:340` (`Bug A`: ragged end reads initial `offset`) and `369-373` (`Bug B`: readback checks `0..32 B` only) are verified in M3.0.4. | Our safe wrapper requires strictly `addr % 32 == 0 && data.len() == 32` per call plus an explicit full-range readback check. |
| **Readback verification** | `rram.c:132-143` runs `cache_flush()` (`fence.i` + `.word 0x500F`) then byte-compares `32 B` volatile reads (up to `2` retries). | **Readback proves ONLY CPU read agreement at that instant** — it does NOT prove brownout margin, future charge retention, or multi-cycle wear endurance. |
| **Model representation** | `SimulatedNvDevice` models non-atomic byte-prefix truncation (`write_32b_torn`). | Real RRAM tears may corrupt non-contiguous bits across a `32 B` line (caught identically by full `16 B` `AES-GCM-SIV` tag verification). |

---

## 4. `APP_OWC[128]` Recovery & Consumption Analysis

Hardware basis (`libs/bao1x-hal/src/acram.rs:20-31, 173-190`, verified in M3.0.4 §5): `APP_OWC[128]` is a single global monotonic slot storing a decimal `u32`, `+1` per `inc()`, permanently capped at **`ONEWAY_MAX_VALUE = 10_000`** (`OneWayErr::IncFail` on exhaustion).

| Scenario | Exact `APP_OWC[128]` Consumption | Protocol Behavior & Exhaustion Outcome |
|---|---|---|
| **Normal checkpoint saves** (up to `2^32 - 1` per epoch) | **`0`** increments | Ping-pong `ResSlot 0/1` absorbs monotonic sequence progression |
| **Crash after reservation / during payload / during footer** (`State #2 / #3`) | **`0`** increments | Valid `Res_alt` recovers `last_consumed_seq = S`; next save uses `S+1` |
| **One interrupted `32 B` reservation write** | **`1`** increment | Enters `RecoveryRequired`; `resolve_via_epoch_advance` bumps OWC `+1` & writes `EpochFence(E+1, 0)` |
| **`N` interrupted reservation writes (or `k` torn `EpochFence` retries)** | **`N`** (or `N + k`) increments | Each recovery cleanly enters a strictly fresh `epoch`, zero nonce reuse |
| **Repeated corrupted-record recovery / raw RRAM tamper DoS** | **`1` per corrupt recovery** (up to `10,000 - start_owc`) | Counter exhaustion forces **permanent `RecoveryRequired` write deadlock** (fail-closed safety; `epoch == 10_000` backup slot stays readable read-only!) |

*Implication:* `APP_OWC[128]` is safe for normal operational checkpoints (`0` wear per save), **cannot be safely retried indefinitely** under repeated physical tears or flash corruption, and intentionally terminates in a read-only write-deadlock once `10,000` is reached rather than risking nonce reuse.

---

## 5. Exact Recovery & Availability Matrix

| NVM State Observed at `boot_from_nv()` | Resulting `ProtocolState` | Write Permission | Read-Only Checkpoint Availability |
|---|---|---|---|
| Both `ResSlots` `0x03` blank AND zero checkpoint bytes exist | **`Available`** (`last_seq = 0`) | Permitted (`seq = 1`) | None (fresh chip) |
| Both `ResSlots` valid in `hw_owc` with `hi - lo == 1`, consistent with ckpt (`max_ckpt <= res_seq`) | **`Available`** (`last_seq = hi`) | Permitted (`seq = hi + 1`) | Highest valid `epoch >= hw_owc` slot recovered |
| One `ResSlot` valid in `hw_owc`, other `0x03` (or `EpochFence(hw_owc, 0)` + old `< hw_owc`), `max_ckpt <= res_seq` | **`Available`** (`last_seq = valid.seq`) | Permitted (`seq = valid.seq + 1`) | Highest valid `epoch >= hw_owc` slot recovered |
| One `ResSlot` torn/corrupt, other valid or `0x03` | **`RecoveryRequired`** | **Denied** until OWC advance | Intact valid `epoch >= hw_owc` slot remains readable |
| Both `ResSlots` torn/corrupt, OR `0x03` while checkpoint data exists | **`RecoveryRequired`** | **Denied** until OWC advance | Valid `epoch >= hw_owc` slot remains readable (if intact) |
| Both `ResSlots` valid, disagree (`diff != 1` in `hw_owc`, clone, `old + seq>0`, or `rec.epoch != hw_owc`) | **`RecoveryRequired`** | **Denied** until OWC advance | Valid `epoch >= hw_owc` slot readable if intact |
| `APP_OWC` ahead of BOTH `ResSlots` (`rec.epoch < hw_owc`) | **`RecoveryRequired`** | **Denied** until OWC advance | Old `< hw_owc` slots rejected (`EpochRejected`) |
| `APP_OWC` exhausted (`hw_owc == 10_000`) + `RecoveryRequired` | **`RecoveryRequired` (Permanent)** | **Permanently Denied** (safe deadlock) | Valid `epoch == 10_000` backup slot stays readable |

**Safety vs. Availability Boundary:** PALIMPSEST strictly prioritizes **preventing nonce reuse over preserving ecosystem write availability**. Backup checkpoint *readability* is preserved whenever an intact authenticated slot meets `epoch >= hw_owc`, even after write-side `RecoveryRequired` lockout.

---

## 6. Test Verification Results (`MEASURED`)

| Suite / Check | Exact Command | Outcome | Coverage |
|---|---|---|---|
| **Crypto + Audit Suite (`no-alloc`)** | `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --no-default-features` | **Exit `0`** (`8/8` `crash_recovery` + `11/11` `crypto_vectors`) | 100% pass across M3.1.0, M3.1.1, M3.1.2, and new M3.1.3 audit tests |
| **Crypto + Audit Suite (`with-alloc`)** | `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --features with-alloc` | **Exit `0`** (`8/8` `crash_recovery` + `11/11` `crypto_vectors`) | Keystore `alloc` profile parity |
| **RV32 `#![no_std]` Checks** | `cargo check --offline --target riscv32imac-unknown-none-elf` (`--no-default-features --lib`, `--features with-alloc --lib`, `--no-default-features --bin rv32_size_probe`) | **Exit `0`** | Clean RV32 compilation with zero project warnings |
| **OpenSSL Reference Vectors** | `python experiments/m3_1_crypto_probe/verify_vectors.py` | **Exit `0`** | Bit-exact match with `cryptography 46.0.7` OpenSSL |

---

## 7. Remaining Blockers Before Hardware Integration

1. `kernel/` & `loader/` verification for `PID 3` `map_memory(..., R | W)` on `[0x6039_A000..0x603D_A000)`.
2. Full `xous-core` build of `services/keystore` (`aes/bao1x` + `riscv32imac-unknown-xous-elf` sysroot).
3. Physical silicon validation of `Reram::write_slice` (`32 B` alignment, `EV_SOFT`/cache coherency, cell wear on `ResSlot 0/1`, brownout behavior) once `v0.10.0-61-g5397e1b48` `boot0` upgrade safety is cleared.
