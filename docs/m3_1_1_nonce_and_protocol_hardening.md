# PALIMPSEST M3.1.1 — Nonce Uniqueness and Cryptographic Protocol Hardening

**Status:** Audit Complete & Prototype Hardened (`Dabao A0` DISCONNECTED; zero `COM6`, hardware, firmware, SDK, or `c_runtime` modifications)  
**Date:** 2026-12-23  
**Prototype Directory:** [experiments/m3_1_crypto_probe/](../experiments/m3_1_crypto_probe/)  
**Baseline Audited:** [m3_1_0_crypto_feasibility.md](m3_1_0_crypto_feasibility.md) & [m3_0_3_trusted_security_architecture.md](m3_0_3_trusted_security_architecture.md) (M3.0.4)

Classification tags used throughout: **`VERIFIED`** (observed in source / executed tests), **`MEASURED`** (direct tool/size/output measurement), **`INFERRED`** (deduced from verified protocol logic), and **`UNRESOLVED`** (requires M3.2–M3.5 RRAM/Xous implementation or physical silicon validation).

---

## 1. Audit of M3.1.0 Nonce Construction

### Exact Wire Nonce Layouts (`VERIFIED` in [src/lib.rs](../experiments/m3_1_crypto_probe/src/lib.rs))

Preserved without silent format changes:
- **Chunk AEAD Nonce (`12 B`, `ChunkMetadata::nonce_bytes`):**
  `epoch_le32 [0..4] || commit_seq_lo_le32 [4..8] || chunk_idx_le16 [8..10] || slot_idx [10] || 0x01 [11]`
- **Commit Metadata AEAD Nonce (`12 B`, `commit_nonce`):**
  `epoch_le32 [0..4] || commit_seq_lo_le32 [4..8] || slot_idx [8] || b"CMT" [9..12]`

Cross-domain disjointness (`Chunk` vs `Commit`): Byte `[11]` is `0x01` for chunks and `b'T'` (`0x54`) for commit metadata, and subkeys `K_tx` (`"gcm-siv-chunk-v1|"`) vs `K_commit` (`"gcm-siv-commit-v1|"`) are independently HKDF-derived from `ckpt_enc` vs `ckpt_auth`.

### Exact Circumstances Under Which Key + Nonce Reuse Could Occur (`VERIFIED` / `INFERRED`)

1. **Silent 64-to-32-bit Sequence Truncation & Wraparound (`VERIFIED` bug in M3.1.0):**  
   `nonce_bytes()` and `commit_nonce()` previously truncated `commit_seq: u64` via `commit_seq as u32` with zero bounds check. Although `derive_commit_subkeys` folds the full 64-bit `commit_seq`, any caller invoking `seal_chunk_in_place` or `seal_commit_metadata` directly with `commit_seq_b = commit_seq_a + 2^32` (or rolling past `u32::MAX`) under a fixed key produced an **identical 12-byte nonce** (e.g., `0x1_0000_002A` truncated identically to `42`).
2. **In-Session Abort / Partial-Write Retry (`INFERRED` in M3.0.3 §5 Step 2 + M3.1.0 stateless API):**  
   M3.1.0 exposed stateless `seal_chunk_in_place` and `seal_commit_metadata` without sequence/chunk tracking, while M3.0.3 §5 Step 2 computed `commit_seq = best_valid_seq + 1`. If an attempt targeted `Slot 1`, encrypted chunks under `(E, seq = N + 1)`, and aborted cleanly inside `PID 3` (leaving `Slot 1` uncommitted), retrying `best_valid_seq + 1` re-issued `(K_tx(E, N+1), nonce(E, N+1, slot=1, chunk))` with different simulation plaintext.
3. **Power-Loss Between Chunk Writes and Commit Footer (`INFERRED` M3.0.4 State #2 / #3 gap):**  
   If power is lost *after* writing chunk(s) to inactive `Slot B` (`epoch = E`, `commit_seq = N + 1`) and *before* writing Commit Footer + advancing volatile SRAM state, `APP_OWC[128]` stays at `E`. Upon reboot, if `probe` inspects only *committed* footers (`best_valid_seq = N`) and writes `Slot B` again with `commit_seq = N + 1`, the rebooted session can reuse `(K_tx(E, N+1), nonce(E, N+1, slot=B, chunk))` across the crash boundary. Because `AES-256-GCM-SIV` is nonce-misuse resistant, this leaks at most deterministic ciphertext equality for identical plaintexts rather than keystream recovery, **but it violates strict unique-nonce invariants** (`UNRESOLVED` until M3.2/M3.3 RRAM persistence adds pre-write header scanning or forced epoch advance).
4. **Concurrent or Duplicate Operations Within Stateless API (`VERIFIED` in M3.1.0):**  
   Nothing prevented sealing `chunk_idx` twice, sealing `commit_metadata` twice, or pairing `K_tx` derived for `(epoch_1, seq_1)` with `ChunkMetadata { epoch_2, seq_2, .. }`.
5. **Non-Reliance on AAD for Uniqueness:**  
   Changing AAD fields (such as `total_chunks` or `plain_len`) while reusing `(key, nonce)` is explicitly treated as a **protocol violation** (`NonceReusePrevented` in `PalSecSession`) rather than acceptable isolation.

---

## 2. Fail-Closed Sequence Exhaustion Policy

Implemented in [src/lib.rs](../experiments/m3_1_crypto_probe/src/lib.rs) while keeping the 12-byte wire nonces intact:

- **Sequence Domain Within an Epoch:** `[PAL_MIN_COMMIT_SEQ ..= PAL_MAX_EPOCH_COMMIT_SEQ] = [1 ..= 0xFFFF_FFFF]` (`1 ..= 4_294_967_295`).
- **`validate_epoch_sequence(commit_seq: u64) -> Result<u32, PalProbeError>`:**
  - `commit_seq == 0` -> `Err(PalProbeError::InvalidSequence)` (rejects zero / uninitialized sequence).
  - `commit_seq > u32::MAX as u64` -> `Err(PalProbeError::SequenceExhausted)` (rejects BEFORE `commit_seq as u32` can silently truncate or wrap low 32 bits to `0`).
- **Upfront Sequence Burn (`PalSecSession::begin_commit`):**
  - `last_issued_seq` advances to `commit_seq` **before** deriving `CommitSubkeys` or encrypting Chunk 0, and stays burned even if `abort_commit()` is called.
  - Passing `Some(seq <= last_issued_seq)` returns `Err(PalProbeError::NonceReusePrevented)`.
  - Calling `begin_commit` after `last_issued_seq == u32::MAX` returns `Err(PalProbeError::SequenceExhausted)` without wrapping.
- **Explicit Epoch Transitions (`PalSecSession::transition_epoch` / `advance_epoch`):**
  - Requires `active_tx.is_none()`.
  - Rejects `next_epoch <= active_epoch` and `next_epoch > max_epoch` (`PAL_APP_OWC_MAX_EPOCH = 10_000`, matching upstream `ONEWAY_MAX_VALUE`), and catches `u32::MAX` addition overflow via `checked_add(1)` (`Err(PalProbeError::EpochRejected)`).
  - Only a valid strictly-increasing epoch transition resets `last_issued_seq` to `0`.

---

## 3. Epoch and Key Lifecycle Review

| Key / Nonce | Inputs Bound in M3.1.0 / M3.1.1 | Effect of Epoch Transition (`E -> E+1`) | Security Implication (`VERIFIED` / `INFERRED`) |
|---|---|---|---|
| `K_pal_id`, `pub_tag` | `COLLATERAL_SECRET`, `UUID \|\| CP_ID`, `dev_mode`, `oem_mode`, `SHA256(receipts \|\| pub)` | **Static** across epochs | Device/boot-chain attestation identity stays constant while `boot1` signing key is unchanged |
| `K_ckpt_enc`, `K_ckpt_auth` (`DerivedPurposeKeys`) | Same root collateral + `CTX` (`palimpsest-v1\|ckpt-enc\|`, `palimpsest-v1\|ckpt-auth\|`) | **Static** across epochs | **No forward/backward secrecy between epochs from parent keys alone**: compromising `K_ckpt_enc`/`K_ckpt_auth` in `PID 3` RAM exposes past/future epochs. Allows recovering valid `epoch >= hw_owc` backup slots without re-reading `COLLATERAL_SECRET` |
| `EpochPurposeKeys` (`derive_epoch_keys`, additive helper) | `K_ckpt_enc`/`K_ckpt_auth` + `"palimpsest-v1\|epoch-enc\|" \|\| epoch_le32` / `"palimpsest-v1\|epoch-auth\|" \|\| epoch_le32` | Changes strictly per `epoch` | Available if future format V3 drops compatibility and wishes to wipe prior epoch parent keys; **not** inserted into `K_tx`/`K_commit` today to preserve M3.0.4/OpenSSL parity |
| `K_tx` (`CommitSubkeys`) | `HKDF-Expand(K_ckpt_enc, "gcm-siv-chunk-v1\|" \|\| epoch_le32 \|\| commit_seq_le64, 32)` | **Rotates** per `(epoch, commit_seq)` | Cryptographically separates every commit and epoch **iff** caller never reuses `(epoch, commit_seq)` (enforced by `PalSecSession`) |
| `K_commit` (`CommitSubkeys`) | `HKDF-Expand(K_ckpt_auth, "gcm-siv-commit-v1\|" \|\| epoch_le32 \|\| commit_seq_le64, 32)` | **Rotates** per `(epoch, commit_seq)` | Independent commit-footer key bound to `(epoch, commit_seq)` |
| Chunk & Commit Nonces | `epoch_le32` in bytes `[0..4]` + bounded `seq_lo` in `[4..8]` | Nonce prefix `[0..4]` shifts cleanly to `E+1` | Prevents nonce collision when `last_issued_seq` resets on valid epoch increment |

**Protocol Claim Boundary:** An epoch transition provides cryptographic isolation **only** because `K_tx`, `K_commit`, nonces, AAD, and `compute_commit_transcript` all bind `epoch`, combined with hardware `APP_OWC[128]` rejecting `hdr.epoch < min_accepted_epoch` (`EpochRejected`). An arbitrary `epoch` number unbound from KDF or hardware monotonic storage would provide no protection.

---

## 4. Associated-Data & Metadata Coverage Audit

| Interpretation / Recovery Field | `ChunkMetadata` AAD (`28 B`) | `build_commit_aad` (`48 B`) | M3.1.1 Canonical `CommitHeaderMetadata` Transcript (`PAL2TRN1`) | M3.1.0 Gap Identified & Resolution |
|---|---|---|---|---|
| **Format `magic`** (`0x5041_4C32`) | Covered (`0..4`) | **ABSENT** (`[3] = 0xAA` constant only) | **Covered** (`PAL2TRN1` + `magic_le32`) | `build_commit_aad` alone did not bind magic; now bound in `CommitHeaderMetadata` transcript |
| **Format `version`** (`2`) | Covered (`4..6`), `!= 2` -> `VersionMismatch` | Covered (`0..2`) | **Covered** | Verified rejected on both chunk & commit |
| **`slot_idx`** (`0 \| 1`) | Covered (`6`) + nonce `[10]` | Covered (`2`) + nonce `[8]` | **Covered** | Added explicit `slot_idx < 2` validation |
| **`epoch`** (`u32`) | Covered (`8..12`) + nonce `[0..4]` + `K_tx` | Covered (`4..8`) + nonce `[0..4]` + `K_commit` | **Covered** + `>= min_accepted_epoch` gate | Verified across KDF, nonce, AAD, and OWC floor |
| **Full `commit_seq`** (`u64`) | Covered (`12..20`, full `64b`) + nonce `[4..8]` (`<= u32::MAX`) + `K_tx` | Covered (`8..16`, full `64b`) + nonce `[4..8]` + `K_commit` | **Covered** | Added `1..=u32::MAX` bounds check preventing truncation |
| **`chunk_idx`** (`u16`) | Covered (`20..22`) + nonce `[8..10]` | Per-chunk tags inside `transcript_sha256` | **Covered** (`(chunk_idx, plain_len, tag)` in order) | `seal` enforces `< total_chunks`; `PalSecSession` enforces strict monotonic `0..N-1` |
| **Chunk `plain_len`** (`u16`) | Covered (`22..24`) & checked `== buf.len()` | Indirect only | **Covered** per chunk + summed against `total_payload_len` | Prevents truncation/extension across chunks |
| **`total_chunks`** (`u16`) | Covered (`24..26`) | **ABSENT directly** | **Covered** (`total_chunks_le16`) | Now verified directly against `chunk_entries.len()` |
| **Checkpoint `total_payload_len`** (`u32`) | **ABSENT** (`ChunkMetadata` is per-chunk) | **ABSENT directly** | **Covered** (`total_payload_len_le32`) | Added to `CommitHeaderMetadata`; validated `<= 126,976 B` & equal to sum of chunk lengths |
| **Commit metadata (`tick`, `plain_crc32`)** | **ABSENT** | **ABSENT directly** (relied on opaque `transcript_sha256`) | **Covered** (`tick_le32`, `plain_crc32_le32`) | Previously delegated completely to caller-computed SHA-256; now canonically hashed in `PID 3` |
| **Flags affecting recovery (`recovery_flags`, `reserved`, `pad`)** | `reserved`/`pad` in AAD, previously **unvalidated** | **ABSENT directly** | **Covered** (`recovery_flags_le32`, `PAL_CKPT_KNOWN_FLAGS_MASK`) | `reserved != 0`, `pad != 0`, and unknown flag bits now rejected upfront |

*Format Stability:* `ChunkMetadata::to_aad_bytes` (`28 B`), `build_commit_aad` (`48 B`), and both `12 B` nonces are **unchanged on the wire**. When M3.2/M3.3 defines physical `64 B` Slot Header / Commit Footer pages in RRAM, the header serialization MUST match `CommitHeaderMetadata` + `PAL2TRN1` rather than passing an ad-hoc hash.

---

## 5. Decryption Failure Handling & Zeroization

In RFC 8452 `AES-256-GCM-SIV`, `decrypt_in_place_detached` must AES-CTR decrypt `buf` in place before computing and constant-time-verifying the SIV authentication tag over `(AAD || plaintext)`. Consequently, upon tag mismatch, `aes_gcm_siv::Aes256GcmSiv::decrypt_in_place_detached` returns `Err` while unauthenticated CTR output remains inside `buf`.

**Hardening Applied (`VERIFIED` in [src/lib.rs](../experiments/m3_1_crypto_probe/src/lib.rs)):**
- `open_chunk_in_place` calls `buf.zeroize()` (`zeroize::Zeroize` volatile-barrier wipe) on **every** failure path:
  - Header/length/reserved/pad/slot validation failure (`InvalidArgument`)
  - `VersionMismatch`
  - Malformed or exhausted sequence (`InvalidSequence` / `SequenceExhausted`)
  - AEAD authentication mismatch (`AuthFailed`)
  - Post-authentication chunk-bounds sanity failure (`chunk_idx >= total_chunks`)
- `PalSecSession::verify_commit_and_open_chunk` likewise calls `buf.zeroize()` on `EpochRejected`, commit transcript/KDF error, commit-footer `AuthFailed`, missing chunk entry, and chunk decryption failure — ensuring zero unauthenticated bytes can ever cross the future `PID 3` IPC boundary.

---

## 6. Compatibility Audit Against M3.0.4 (`docs/m3_0_3_trusted_security_architecture.md`)

1. **`PalSecSaveBegin` untrusted `commit_seq_lo/hi` & `best_valid_seq + 1` rule (INCOMPATIBILITY REQUIRING M3.3 FIX):**  
   M3.0.3 §3 (`PalSecSaveBegin`) had the untrusted application supply `commit_seq_lo/hi`, and §5 Step 2 computed `commit_seq = best_valid_seq + 1`. M3.1.1 proves that `PID 3` itself MUST own sequence allocation monotonically inside `PalSecSession` (ignoring or rejecting non-monotonic caller sequences). Furthermore, across reboot after a State #2/#3 torn write to `Slot B`, relying solely on *committed* `best_valid_seq + 1` risks repeating `(epoch, best_valid_seq + 1, slot_B)` unless M3.2/M3.3 either (a) probes uncommitted slot headers for `max_seen_seq` before invalidation or (b) bumps `APP_OWC[128]` before reusing an aborted epoch sequence.
2. **Sequence Upper Bound (`2^32 - 1` per epoch):**  
   M3.0.4 specified `u64` `commit_seq` in IPC while hashing `commit_seq_lo_le32` into the 12-byte nonce without specifying an exhaustion stop before `2^32`. M3.1.1 adds explicit fail-closed enforcement at `PAL_MAX_EPOCH_COMMIT_SEQ = 0xFFFF_FFFF`.
3. **`CommitHeaderMetadata` & Recovery Flags:**  
   M3.0.3 §2 defined `T_slot = SHA-256(header_bytes || chunk_tags || plain_crc32)` conceptually without pinning exact byte order or `recovery_flags` (`bump_epoch`). M3.1.1 defines the exact `PAL2TRN1` preimage (`CommitHeaderMetadata` + chunk `(idx, len, tag)` tuples) without changing the `48 B` `build_commit_aad`.
4. **Upstream `c_runtime` (`pal_checkpoint.c` V1 `PALC`):**  
   Remains completely unmodified (`0` edits); inner V1 CRC serialization remains decoupled from outer `PID 3` `PAL2` AEAD storage.

---

## 7. Verification Summary (`MEASURED` Results)

| Check | Exact Command | Result | Coverage |
|---|---|---|---|
| **OpenSSL Reference Vectors** | `python experiments/m3_1_crypto_probe/verify_vectors.py` | **Exit `0`** | Independent `cryptography 46.0.7` OpenSSL vectors (`EMPTY_0`, `SHORT_13`, `B32`, `MAX_3968`, `RAW_4096`, `COMMIT_META_TAG`) unchanged |
| **Rust Unit & Hardening Suite (`no-alloc`)** | `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --no-default-features` | **Exit `0` (`11 passed; 0 failed`)** | All 6 M3.1.0 tests + 5 new M3.1.1 hardening/negative tests |
| **Rust Unit & Hardening Suite (`with-alloc`)** | `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --features with-alloc` | **Exit `0` (`11 passed; 0 failed`)** | Identical 11/11 pass matching keystore `alloc` feature |
| **RV32 `#![no_std]` Lib & Bin Check** | `cargo check --offline --target riscv32imac-unknown-none-elf` | **Exit `0`** (`--no-default-features` & `--features with-alloc`) | Clean RV32IMAC compile with zero `std` dependencies |

**New M3.1.1 Negative Tests Verified in [tests/crypto_vectors.rs](../experiments/m3_1_crypto_probe/tests/crypto_vectors.rs):**
1. `sequence_boundary_exhaustion_and_wraparound_rejected` — `1`, `u32::MAX` (last valid), `u32::MAX + 1` (first rejected), `0`, `0x1_0000_002A` wrap collision, `u64::MAX`, and post-limit exhaustion in `PalSecSession`.
2. `epoch_lifecycle_key_isolation_and_rollback_rejection` — static root keys vs rotated epoch/`K_tx`/`K_commit` keys, monotonic epoch transition, active-tx transition reject, post-abort sequence burn (`seq = 2` not reused), `PAL_APP_OWC_MAX_EPOCH` & `u32::MAX` overflow reject, stale epoch rollback reject + buffer wipe.
3. `protocol_prevents_nonce_reuse_across_chunks_commits_slots_and_aborts` — duplicate chunk index reject, out-of-order chunk / premature commit reject, repeated `finalize_commit` reject, same/lower `commit_seq` reject on same or alternate slot, aborted save slot reuse advancing sequence (`seq = 2` -> `3`), invalid `slot_idx >= 2` reject.
4. `commit_transcript_and_aad_cover_every_interpretation_field` — single-bit/field tamper rejection + buffer wipe across `magic`, `version`, `tick`, `plain_crc32`, `recovery_flags`, `total_payload_len`, plus full multi-chunk transcript verification.
5. `open_chunk_wipes_buffer_on_every_failure_and_rejects_aad_mismatch_same_nonce` — full `3,968 B` scratch buffer zero-wipe check across `AuthFailed` (wrong key, wrong-epoch key/meta mismatch, same-nonce modified AAD `total_chunks`, tampered tag), `InvalidArgument`, `VersionMismatch`, `InvalidSequence`, and `SequenceExhausted`.
