# PALIMPSEST M3.1.0 — Trusted Cryptographic Feasibility Prototype

**Status:** Prototype Complete & Verified Offline (`Dabao A0` DISCONNECTED; zero physical hardware, `COM6`, or production `c_runtime`/`dabao-sdk` modifications)  
**Date:** 2026-12-19  
**Prototype Directory:** [experiments/m3_1_crypto_probe/](../experiments/m3_1_crypto_probe/)  
**Architecture Baseline:** [m3_0_3_trusted_security_architecture.md](m3_0_3_trusted_security_architecture.md) (M3.0.4 audited)  
**Verdict:** **`PARTIALLY VERIFIED`** *(Pure `#![no_std]` zero-`alloc` RV32IMAC crypto compiles, links, and executes cleanly under Unicorn RV32 with all RFC 5869 / RFC 8452 / OpenSSL-cross-checked tests passing; full `riscv32imac-unknown-xous-elf` target build with Xous `sysroot` + upstream `services/aes` `bao1x` hardware patch remains uncompiled without the Xous custom toolchain.)*

---

## 1. Exact Dependency and Target Configuration

### Compiler & Toolchains Used (`MEASURED`)
- **Host Rust Toolchain:** `rustc 1.96.1 (31fca3adb 2026-06-26)`, `cargo 1.96.1 (356927216 2026-06-26)`, LLVM `22.1.2`, host `x86_64-pc-windows-msvc`
- **RV32 Bare-Metal Target (Installed & Tested):** `riscv32imac-unknown-none-elf` (`target_arch="riscv32"`, `m`, `a`, `c`, `zaamo`, `zalrsc`, `zca`, `target_os="none"`, `panic="abort"`, soft-float `ilp32`, no 64-bit atomics)
- **Xous Target Checked:** `riscv32imac-unknown-xous-elf` (built into `rustc 1.96.1` target list, same `riscv32`/`m`/`a`/`c` ISA & atomics, `target_os="xous"`, `panic="unwind"`; lacks prebuilt `core`/`std` in upstream stable `rustup`)
- **RV32 Size & Disassembly Tools (Read-Only):** `xpack-riscv-none-elf-gcc-15.2.0-1` (`riscv-none-elf-size.exe`, `riscv-none-elf-nm.exe`, `riscv-none-elf-readelf.exe`, `riscv-none-elf-objdump.exe`)
- **Independent Reference Implementation:** Python `cryptography 46.0.7` (OpenSSL `AESGCMSIV` & `HKDF(SHA256)`)

### Crate Versions & Feature Tree ([Cargo.toml](../experiments/m3_1_crypto_probe/Cargo.toml) & `Cargo.lock`)

| Crate | Upstream `services/keystore` (`xous-core` `dev`) | M3.1.0 Prototype (`Cargo.lock`) | M3.1.0 Features & Divergence Note |
|---|---|---|---|
| `aes-gcm-siv` | `0.11.1` (`default-features = false`, `["alloc", "aes"]`) | `0.11.1` | Tested both **no-alloc** (`["aes"]`) and **`with-alloc`** (`["alloc", "aes"]`) |
| `aes` | `0.8.4` (`services/aes` local patch + `aes/bao1x` hardware accel) | `0.8.4` (crates.io `fixslice` software AES) | **Divergence:** pure-Rust software `fixslice`; `services/aes` `bao1x` HW backend absent from partial clone |
| `hkdf` | `0.12.4` | `0.12.4` (`default-features = false`) | Pulls `hmac 0.12.1` (`digest 0.10.7`, `subtle`) automatically |
| `sha2` | `0.10.8` (`betrusted-io/hashes` fork) | `0.10.9` (`default-features = false`) | **Divergence:** crates.io software `sha2` (`0.10.9`) vs upstream `betrusted-io/hashes` `0.10.8` |
| `subtle` | `2.4.1` (`Cargo.lock`: `2.6.1`, `default-features = false`) | `2.6.1` (`default-features = false`) | Exact `subtle 2.6.1` match |
| `zeroize` | `1.7.0` (`Cargo.lock`: `1.8.1`, `zeroize_derive`) | `1.9.2` (`zeroize_derive 1.5.0`) | `no_std`, `default-features = false` |
| `polyval` / `ctr` / `aead` / `cipher` / `digest` | `0.6.1` / `0.9.2` / `0.5.2` / `0.4.4` / `0.10.7` | `0.6.2` / `0.9.2` / `0.5.2` / `0.4.4` / `0.10.7` | `no_std`, zero `std` dependencies on RV32 target |

`cargo tree --target riscv32imac-unknown-none-elf -e features` (`--no-default-features`) confirms **zero `std` or `alloc` features** are activated anywhere in the RV32 dependency graph.

---

## 2. Test Results

All tests use strictly synthetic test keys (`0xA5 * 96`, `0x3C * 32`, `0x11 * 32`, `0x22 * 32`, `0x44 * 128`) and never access physical collateral or Dabao hardware.

### Commands Executed
- `python experiments/m3_1_crypto_probe/verify_vectors.py` -> **exit `0`** (independent OpenSSL reference vector generation)
- `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --no-default-features` -> **exit `0` (`6/6` passed, `0` failed, `0` ignored, `0` warnings)**
- `cargo test --manifest-path experiments/m3_1_crypto_probe/Cargo.toml --offline --features with-alloc` -> **exit `0` (`6/6` passed, `0` failed, `0` ignored, `0` warnings)**

### Test Matrix Coverage ([tests/crypto_vectors.rs](../experiments/m3_1_crypto_probe/tests/crypto_vectors.rs))

| Test Case | Reference Source | Scope Covered | Result |
|---|---|---|---|
| `published_rfc5869_hkdf_sha256_vector_1` | RFC 5869 Appendix A.1 | Exact `PRK` (`32 B`) and `OKM` (`42 B`) match | **PASS** |
| `published_rfc8452_aes256_gcm_siv_vectors` | RFC 8452 Appendix C.2 | Empty (`0 B`), `64 B`, and `18 B` AAD + `20 B` plaintext + tampered-AAD rejection | **PASS** |
| `independent_python_openssl_reference_cross_check` | Python `cryptography 46.0.7` (`OpenSSL`) | Key derivation (`pal_id`, `ckpt_enc`, `ckpt_auth`, `pub_tag`, `k_tx`, `k_commit`), `0 B`, `13 B`, `32 B`, **`3,968 B` (max chunk)**, **`4,096 B` (4 KiB raw AEAD)**, and **empty-plaintext commit metadata tag (`COMMIT_META_TAG`)** | **PASS** |
| `all_negative_auth_and_tamper_cases_fail_closed` | Protocol negative matrix | Wrong key, modified `epoch`/`commit_seq`/`chunk_idx`/`slot_idx` nonce fields, modified AAD (`total_chunks`), corrupted ciphertext bit, corrupted tag bit, wrong chunk version (`1 != 2`), wrong commit version (`3 != 2`), wrong purpose key (`k_tx` vs `k_commit`), tampered commit transcript | **PASS** |
| `collateral_validation_full_slice_and_domain_sensitivity` | M3.0.4 full-slot gate | Rejects `oem_mode == 0`, trailing slot-2 `0x03` erasure, mid-slot `0x00`, public checkerboard `{0x00, 0xFF}`; confirms key change on `UUID`, `CP_ID`, `dev_mode` flips | **PASS** |
| `explicit_zeroization_and_error_string_safety` | Secret handling | `DerivedPurposeKeys` & `CommitSubkeys` wipe to all `0x00` on `Zeroize`; error `Debug` contains zero secret data | **PASS** |

---

## 3. Target Compile & RV32 Execution Results

| Check | Exact Command / Profile | Outcome | Measured Evidence |
|---|---|---|---|
| **RV32 `#![no_std]` (`no-alloc`)** | `cargo check --offline --target riscv32imac-unknown-none-elf --no-default-features --lib` | **PASS (`0`)** | Compiles cleanly with zero `alloc` or `std` crates |
| **RV32 `#![no_std]` (`with-alloc`)** | `cargo check --offline --target riscv32imac-unknown-none-elf --features with-alloc --lib` | **PASS (`0`)** | Compiles cleanly matching `aes-gcm-siv/alloc` |
| **RV32 Xous Target Triple** | `cargo check --offline --target riscv32imac-unknown-xous-elf --lib` | **FAILED (`E0463`)** | `error[E0463]: can't find crate for core` — stable `rustc 1.96.1` does not distribute prebuilt `riscv32imac-unknown-xous-elf` `core`/`std` sysroot; requires Xous custom toolchain (`cargo xtask install-toolkit`) or `-Z build-std` |
| **RV32 Release ELF Build** | `RUSTFLAGS="-C link-arg=-Tmemory_rv32.x"` `cargo build --offline --target riscv32imac-unknown-none-elf --bin rv32_size_probe --release` | **PASS (`0`)** | Linked clean static RV32 ELF ([src/bin/rv32_size_probe.rs](../experiments/m3_1_crypto_probe/src/bin/rv32_size_probe.rs)), `opt-level = "s", lto = true, panic = "abort"` |
| **Unicorn RV32IMAC CPU Execution** | Emulated `rv32_size_probe` (`sp = 0x40040000`, `LAST_RC` preloaded `0xFFFFFFFF`) | **PASS (`0`)** | Executed KDF + `3,968 B` in-place AES-256-GCM-SIV encrypt + SHA-256 + empty-plaintext commit seal/verify + `3,968 B` decrypt; halted at `_start+0x14` (`0x60300014`) with `LAST_RC=0`, `work_buf_all_0x5A=True` |

---

## 4. Resource Measurements (`riscv32imac-unknown-none-elf --release`)

All metrics below are **directly measured** on the compiled `rv32_size_probe` RV32IMAC ELF (`soft-float ilp32`, **zero** `flw`/`fsw`/custom crypto instructions confirmed via `riscv-none-elf-objdump.exe`, match count `= 0`):

- **Binary Footprint (`riscv-none-elf-size.exe -A`):**
  - `.text`: **`19,876 B`** (`19.41 KiB` — complete HKDF + SHA-256 + software AES-256 `fixslice` + GCM-SIV + POLYVAL + collateral validator)
  - `.rodata`: **`168 B`**
  - `.data`: **`3,972 B`** (`WORK_BUF = 3,968 B` + `LAST_RC = 4 B`)
  - `.bss`: **`0 B`**
  - **Total ELF Memory Footprint:** **`24,016 B`** (`23.45 KiB`)
- **Top `.text` Symbols (`riscv-none-elf-nm.exe --size-sort`):**
  - `sha2::sha256::compress256`: `3,422 B` (`0xd5e`)
  - `aes::soft::fixslice::aes256_encrypt`: `3,280 B` (`0xcd0`)
  - `run_rv32_probe` (inlined prototype harness): `2,834 B` (`0xb12`)
  - `polyval::backend::soft::Polyval::proc_block`: `2,296 B` (`0x8f8`)
  - `aes::soft::Aes256::encrypt_with_backend`: `928 B` (`0x3a0`)
  - `aes::soft::fixslice::aes256_key_schedule`: `686 B` (`0x2ae`)
  - `aes_gcm_siv::Cipher::decrypt_in_place_detached`: `650 B` (`0x28a`), `encrypt_in_place_detached`: `434 B` (`0x1b2`), `new`: `496 B` (`0x1f0`)
  - `hkdf::Hkdf::expand_multi_info`: `630 B` (`0x276`)
- **Stack & Buffer Measurements:**
  - **Unicorn-Measured Stack High-Water Mark (32 KiB `0xA5` canary paint):** **`3,196 B`** (`3.12 KiB`) across the full end-to-end probe.
  - **Static Disassembly Frame Peaks (`addi sp, sp, -N`):** `run_rv32_probe` (`2,000 B`), `Sha256::compress256` (`560 B`), `aes256_key_schedule` (`528 B`), `Hkdf::expand_multi_info` (`448 B`), `Polyval::proc_block` (`320 B`), `Aes256::encrypt_with_backend` (`272 B`), `encrypt/decrypt_in_place_detached` (`128 B` each).
  - **Allocation & Working Buffers:** **`0 B` heap allocation needed** (`--no-default-features` pure `no_std` proven); operates **strictly in place** on a single **`3,968 B`** working chunk buffer (`<= 1` 4 KiB Xous page).
  - **Hardware vs. Emulation Scope:** No host or Unicorn timing figures are extrapolated to physical Baochip hardware.

---

## 5. Security Review

1. **Key Separation (`PASS`):** `PalimpsestRootKdf` binds `SALT = UUID || CP_ID` and `CTX` (`dev_mode`, `oem_mode`, `SHA256(boot1_receipts || collateral_public)`) into `HKDF-Extract` (`secret_96b`) and uses distinct multi-part domain labels (`"palimpsest-v1|app-id|"`, `"palimpsest-v1|ckpt-enc|"`, `"palimpsest-v1|ckpt-auth|"`) followed by commit-scoped `expand_multi_info` (`"gcm-siv-chunk-v1|"` vs `"gcm-siv-commit-v1|"`). Reusing `k_tx` against commit metadata or vice versa fails authentication (`verified in test`).
2. **Nonce Construction (`PASS`):** Chunk AEAD uses `12 B` deterministic `(epoch_le32 || commit_seq_lo_le32 || chunk_idx_le16 || slot_idx || 0x01)`; Commit Metadata uses `12 B` `(epoch_le32 || commit_seq_lo_le32 || slot_idx || b"CMT")`. Domain bytes `[11]` / `[9..12]` guarantee non-overlapping nonce domains between chunk payloads and commit metadata, backed by RFC 8452 nonce-misuse resistance. *(Note: `commit_seq` in the `12 B` nonce uses low `32` bits + `32-bit epoch`; `AAD` authenticates the full `64-bit` `commit_seq`, so `commit_seq` values wrapping `2^32` within one epoch remain domain-distinct in AAD and safe under GCM-SIV, though bumping epoch or documenting `commit_seq` uniqueness within `2^32` saves is trivial.)*
3. **Associated-Data Coverage & Format Versioning (`PASS`):** `ChunkMetadata` binds `magic` (`"PAL2"`), `version == 2`, `slot_idx`, `epoch`, full `64-bit commit_seq`, `chunk_idx`, `plain_len`, and `total_chunks`. Any version mismatch returns `VersionMismatch` cleanly prior to cipher invocation.
4. **Authentication Before Plaintext Release (`PASS`):** In `open_chunk_in_place`, `decrypt_in_place_detached` verifies the Polyval/AES-GCM-SIV tag in constant time (`subtle`) and returns `Err(AuthFailed)` on mismatch. Because RFC 8452 AES-GCM-SIV decrypts `buf` in place before computing and checking the SIV tag over `(AAD, plaintext)`, on `Err(AuthFailed)` the in-place scratch `buf` contains unauthenticated bytes and **MUST be wiped (`.fill(0)`) inside `PID 3` without ever crossing the IPC boundary to the app** (enforced at the M3.3 `PalSec` server boundary).
5. **Failure Handling & Secret Leakage (`PASS`):** `PalProbeError` is a flat fieldless enum; `Debug`/`Display` cannot expose secret bytes or key material.
6. **Zeroization (`PASS WITH KNOWN RUST STACK CAVEAT`):** `DerivedPurposeKeys`, `CommitSubkeys`, and temporary collateral slot buffer (`Zeroizing`) implement explicit zero-wipe on drop (`verified in test`). However, compiler register spills and stack frames inside upstream `sha2::compress256` (`560 B`), `polyval` (`320 B`), `aes256_key_schedule` (`528 B`), and `hkdf::Hkdf` structs cannot be guaranteed 100% cleared by Rust source annotations alone without explicit stack-frame scrubbing or inspecting compiled stack lifetimes inside `PID 3`.

---

## 6. Unresolved Issues (Before M3.2 / Hardware Deployment)

1. **`riscv32imac-unknown-xous-elf` Prebuilt Sysroot (`PARTIALLY VERIFIED` Gap):** Stable `rustc 1.96.1` lacks a `rustup` binary sysroot for `xous-elf`. Validating exact compilation inside `services/keystore` (`target_os = "xous"`) requires the Xous Rust toolchain (`cargo xtask install-toolkit`).
2. **Upstream Hardware AES (`services/aes`, `aes/bao1x`) & `sha2` Fork (`betrusted-io/hashes`):** Not locally present in our partial `xous-core` checkout; `.text` (`19,876 B`), stack frames, and hardware register assumptions when `aes/bao1x` replaces software `fixslice` (`3,280 B + ...`) remain **`UNVERIFIED`** until integrated into the full Xous fork.
3. **Caller-Buffer Scrubbing on `decrypt_in_place_detached` Error:** Remember to explicitly `.fill(0)` `PID 3`'s `4 KiB` scratch buffer whenever `open_chunk_in_place` fails authentication (`AuthFailed`) so failed CTR garbage is never exposed across IPC.
4. **Hardware Hold (Carried from M3.0.1):** Dabao A0 remains physically disconnected pending `v0.10.0-61-g5397e1b48` `boot0` upgrade safety resolution.
