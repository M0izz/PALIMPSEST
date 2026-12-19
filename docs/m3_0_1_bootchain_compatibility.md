# PALIMPSEST M3.0.1 — Dabao A0 Boot Chain Compatibility Investigation

**Status:** Read-Only Architectural & Historical Audit (No hardware touched; physical Dabao A0 remained disconnected)  
**Date:** 2026-12-19  
**Reference Baseline:** `betrusted-io/xous-core` `dev` branch (`19bdc467`) vs. installed board firmware `v0.10.0-61-g5397e1b48` (`5397e1b48`, 2026-02-16)  
**Board State Under Audit (Historical Milestone 0 Read-Only Capture):** Dabao A0, `boot0` (`bao1`), `boot1` (`bao1`), next stage (`beta`), `DEVELOPER_MODE == 0`, `OEM_MODE == 0`, `bootwait` enabled, `AltBootCoding == PrimaryPartition`, `Collateral erased`, `CM7 & debug confirmed fused off`.

Every substantive claim in this document carries an explicit evidence classification:
- **VERIFIED FROM SOURCE** — directly observed in `xous-core` (`dev` or commit `5397e1b48`), `dabao-sdk`, or `palimpsest` source files.
- **VERIFIED FROM DOCUMENTATION** — directly observed in `README-baochip.md`, `BOOTCHAIN.md`, `signing/README.md`, or `devkey/README.md`.
- **INFERRED** — derived strictly from verified source logic without modifying or running hardware.
- **UNKNOWN** — cannot be established from the inspected repositories or Milestone 0 logs alone.
- **REQUIRES PHYSICAL VALIDATION** — runtime or silicon behavior that can only be established on physical Dabao A0 hardware.

---

## 1. Executive Verdict

**Do NOT green-light flashing yet.** Source and git-history inspection reveals **four critical compatibility and architectural blockers** between our Dabao A0's factory `v0.10.0-61-g5397e1b48` boot chain and the current `betrusted-io/xous-core` `dev` workflow:

1. **Our existing `boot0` (`5397e1b48`) lacks `Boot1DeveloperState`, `check_counter_sig()`, PQ verification, and the unsigned-header jump fix (`#945`):**
   - `VERIFIED FROM SOURCE`: `5397_boot0_main.rs` (`v0.10.0-61-g5397e1b48`) only checks `AltBootCoding` (`lines 325-334`) and preserves collateral without calling `check_counter_sig()` (`lines 202-212`). `Boot1DeveloperState`, `boot-updater`, `force-stage`, `SignaturePqInFlash`, `SignatureAppendixInFlash`, and `check_counter_sig()` were all added **months later** (June–August 2026, commits `97b2d2b0`, `b19b3541`, `3167e5ba`, `cff70932`, `85de0430`, `41030f84`, `012ace55`) ahead of `v0.10.2`.
   - **Consequence (`INFERRED`):** Running `cargo xtask bao1x-boot-updater` **without** also updating `boot0` leaves `5397e1b48` `boot0` in place — meaning `--loader-feature force-stage` fallback **will not work**, and `boot0` **will not enforce** third-party manifest counter-signatures. Conversely, updating `boot0` via `boot-updater --loader-feature boot0` on A0 overwrites `0x6000_0000` (unrecoverable brick on mid-write power loss) and signs `boot0` with publicly disclosed `dev.key` unless Baochip supplies a `bao1`-signed `v0.10.2+` `boot0`.
2. **Upstream `xtask` for Dabao (`bao1x-boot-updater`) omits the `boot0` feature by default:**
   - `VERIFIED FROM SOURCE`: `xtask/src/builder.rs:1063` passes `--no-default-features` when building loader/updater targets, overriding `boot-updater/Cargo.toml:54` (`default = ["oem-baosec-lite", "boot0"]`). `xtask/src/main.rs:910-932` (`bao1x-boot-updater-lite`) explicitly adds `.add_loader_feature("boot0")`, whereas `xtask/src/main.rs:934-949` (`bao1x-boot-updater` for Dabao) does **not**.
3. **Pure C99 baremetal cannot read `COLLATERAL_SECRET` after `boot1` seals `Coreuser`:**
   - `VERIFIED FROM SOURCE`: `COLLATERAL_SECRET` (`slots 261..264`) requires `PartitionAccess::Fw0` (`libs/bao1x-api/src/offsets/common.rs:382-383`). Before jumping to any `baremetal` or `loader` image, `boot1` calls `seal_boot1_keys()` -> `Coreuser::protect()`, which maps `ASID 0` to `Fw1` (`LEAST_TRUSTED_USER`), sets `CONTROL_INVERT_PRIV = 1`, and locks `PROTECT = 1` (`bao1x-boot/boot1/src/secboot.rs:15-24, 142`; `libs/bao1x-hal/src/coreuser.rs:156-170`).
   - **Consequence (`INFERRED` + `REQUIRES PHYSICAL VALIDATION`):** Standard M-mode C99 baremetal (`satp = 0`, `ASID = 0`) is locked to `Fw1` and denied read access to `COLLATERAL_SECRET`. Only Xous `PID 3` (`ASID 3 -> Fw0`, `services/keystore`) is an upstream-supported reader of `Fw0` slots.
4. **Dabao A0 does not enforce RRAM code-area hardware protection against M-mode code:**
   - `VERIFIED FROM SOURCE`: On A0 stepping, `SFR_RRCCR` bit 12 (`SECURITY_MODE`) can be cleared in software (`bao1x-boot/boot0/src/main.rs:63-67`, `bao1x-boot/boot-updater/src/rram.rs:22-30`). Production A1 hardwires this protection on. Thus, even with `boot1` replacement, A0 is a **functional integration prototype**, not an A1-grade tamper boundary against M-mode exploits.

**Strategic Verdict:** For PALIMPSEST's C99 evolution engine, **Architecture B (C99 engine compiled via `pal_hal_t` inside a thin Rust Xous detached app backed by `services/keystore` at PID 3)** is the least complex architecture that achieves genuine `COLLATERAL_SECRET`-backed key isolation without rewriting PALIMPSEST in Rust — **contingent on** first resolving the `v0.10.0` `boot0` upgrade path (Section 9, Question 1) and verifying `services/keystore` KDF integration for `board-dabao`.

---

## 2. Historical Firmware Compatibility Matrix

Comparison across our installed factory revision (`5397e1b48`), `v0.10.1` (`bcfdca40`, 2026-05-14), `v0.10.2` (`afa89859`), and `origin/dev` (`19bdc467`):

| Capability / Layout Property | Installed `v0.10.0-61-g5397e1b48` (2026-02-16) | `v0.10.1` (`bcfdca40`, 2026-05-14) | `v0.10.2` (`afa89859`) & `dev` (`19bdc467`) | Impact on Compatibility (`VERIFIED FROM SOURCE` / `INFERRED`) |
|---|---|---|---|---|
| `BOOT0_START` / `BOOT1_START` / `LOADER_START` | `0x6000_0000` / `0x6002_0000` / `0x6006_0000` (`5397_common.rs:8-11`) | Same | Same (`common.rs:8-11`) | Compatible (`VERIFIED FROM SOURCE`) |
| `SIGBLOCK_LEN` / `UNSIGNED_LEN` / `BAOCHIP_SIG_VERSION` | `768` / `132` / `0x100` (`5397_signatures.rs:5-8, 61`) | Same (before PQ) | `768` / `132` / `0x100` (`signatures.rs:6-8, 67`) | Compatible classic header (`VERIFIED FROM SOURCE`) |
| Entry jump target in `validate_image()` | `img_offset + 0` (`_jal_instruction` -> `StaticsInRom` -> `_start`) (`5397_sigcheck.rs:309`) | Pre-PR `#945` (`ebd3e5e5`) | `img_offset + 0x400` (`HEADER_LEN = SIGBLOCK_LEN + StaticsInRom`) (`sigcheck.rs:478-491`) | Forward-compatible: `xous-sign-image` still writes `_jal_instruction` (`sign_image.rs:411`) & `xous-copy-object` writes `JUMP_INSTRUCTION` (`xous-copy-object.rs:58`) (`VERIFIED FROM SOURCE`) |
| `Boot1DeveloperState` (`OWC 17`) & `--loader-feature force-stage` | **Absent** (`5397_boot0_main.rs:325`, `5397_common.rs`) | **Absent** (added PR `#950` `3167e5ba`/`cff70932`, Aug 2026) | **Present** (`common.rs:124-143`, `boot0/src/main.rs:201-227`) | **Breaking gap if `boot0` not upgraded:** `force-stage` auto-fallback is ignored by `5397` `boot0` (`VERIFIED FROM SOURCE`) |
| `boot-updater` crate | **Absent** (added PR `#950` `b19b3541`, Aug 2026) | **Absent** | **Present** (`bao1x-boot/boot-updater/`) | `5397` `boot1` can flash `boot-updater.uf2` to `BAREMETAL_START` (`0x6006_0000`) as `FunctionCode::Baremetal` (`VERIFIED FROM SOURCE`) |
| `BOOT0_TO_ALTBOOT1` (`0x6006_0000`) | Present; accepts `Boot1`, `UpdatedBoot1`, `Baremetal` (`5397` `pubkeys/mod.rs`) | Same | Same (`pubkeys/mod.rs:78-87`) | `5397` `boot0` falls back to `boot-updater` (`Baremetal`) if `BOOT1` fails sigcheck (`VERIFIED FROM SOURCE`) |
| `boot1` `"uf2"` write lower bound | Always `>= BAREMETAL_START` (`0x6006_0000`) (`5397_boot1_repl.rs:145`) | Same (`97b2d2b0` landed Jun 23 2026) | `alt-boot1` allows `BOOT1_START..BAREMETAL_START` (`repl.rs:170-177`) | `5397` `boot1` cannot flash `BOOT1_START` directly (`VERIFIED FROM SOURCE`) |
| `COLLATERAL` slots (`261..=264`) | Single `COLLATERAL: 261..265` (`PartitionAccess::Fw0`) (`5397_common.rs:260`) | Pre-PR `#967` | Split into `COLLATERAL_SECRET (261..264, Fw0)` + `COLLATERAL_PUBLIC (264, Open)` (`common.rs:382-389`) | `dev` `boot1::check_slots()` sets slot `264` to `Open` (`VERIFIED FROM SOURCE`) |
| `check_counter_sig()` & `SignatureAppendixInFlash` | **Absent** (`5397_boot0_main.rs:202-212`) | **Absent** (added PR `#967` `41030f84`, Jul–Aug 2026) | **Present** (`boot0/src/main.rs:365-388`, `sigcheck.rs:1107-1135`) | **Security gap if `boot0` not upgraded:** `5397` `boot0` does not verify third-party countersignatures (`VERIFIED FROM SOURCE`) |
| `thirdparty` `boot1` feature (`OEM_MODE`, TRNG collateral init) | **Absent** (added PR `#967` `484d8a25`, `012ace55`) | **Absent** | **Present** (`boot1/Cargo.toml:58`, `boot1/src/main.rs:479-549`) | Requires `dev` / `v0.10.2+` `boot1` (`VERIFIED FROM SOURCE`) |
| PQ (`SLH-DSA`) header fields (`pubkeys_pq`, `pq_enabled`) | **Absent** (`5397_signatures.rs`) | **Absent** (added PR `#920` `85de0430`) | **Present** (`signatures.rs:314-317`), optional unless `REQUIRE_PQ != 0` | `5397` `boot0` ignores PQ fields; `dev` `boot0` makes PQ optional when `REQUIRE_PQ == 0` (`VERIFIED FROM SOURCE`) |
| Anti-rollback (`anti-rollback.hjson`) | `boot0/boot1` integer values not printed by `v0.10.0` `audit` (`COM6` log L178) | `UNKNOWN` | `boot0: 2`, `boot1: 2`, `loader/kernel/app/baremetal: 1` (`anti-rollback.hjson:14-22`) | Both `5397_sigcheck.rs:288` and `dev` auto-advance OWC if delta `< ONEWAY_MAX_DELTA` (`VERIFIED FROM SOURCE`) |

---

## 3. `boot-updater` and `alt-boot1` Requirements

### Exact Mechanism on `v0.10.0-61-g5397e1b48`
1. **Why `5397` `boot1` cannot directly flash `BOOT1_START`:** `5397_boot1_repl.rs:145-147` restricts `"uf2"` writes to `[BAREMETAL_START, RRAM_STORAGE_LEN)` (`0x6006_0000..`). There is no `alt-boot1` UF2 carve-out in `5397e1b48` (`97b2d2b0` was added 4 months later) (`VERIFIED FROM SOURCE`).
2. **How `alt-boot1` worked pre-`boot-updater` (`README-baochip.md:59-75`, `5397_boot1_repl.rs:331-345`):**
   - `5397` `boot1` supports `altboot toggle` (increments `AltBootCoding`), and `5397` `boot0` supports `BOOT0_TO_ALTBOOT1` (`0x6006_0000`).
   - Flashing a `dev` `bao1x-alt-boot1.uf2` into `0x6006_0000` and toggling `altboot` boots `dev`'s `alt-boot1` (`BOOT1` built with `alt-boot1` feature), which opens UF2 writes to `BOOT1_START..BAREMETAL_START` (`repl.rs:174-177`).
   - **Limitation:** `bao1x-alt-boot1` **never updates `boot0`** (`VERIFIED FROM SOURCE`).
3. **How `boot-updater.uf2` works (`bao1x-boot/boot-updater/src/main.rs` & `update.rs`):**
   - `boot-updater` is linked at `0x6006_0400` (`BAREMETAL_START + 0x400`) and signed as `FunctionCode::Baremetal` (`6`), so `5397` `boot1` accepts it over UF2 at `0x6006_0000` and boots it via `BOOT1_TO_LOADER_OR_BAREMETAL` (`VERIFIED FROM SOURCE`).
   - Inside `boot-updater/src/main.rs:102-186`:
     1. Forces `BootWaitCoding` to `Enable` (`lines 102-106`, no-op if already enabled).
     2. Asserts USB `SE0` on both Baosec and Dabao (`PC13`) pins (`lines 136-139`) so host USB cannot collide during RRAM writes.
     3. Runs `update::run(&mut csprng)`:
        - Verifies embedded `BOOT0` (if `#[cfg(feature = "boot0")]`, `lines 40-66`) and `BOOT1` (`lines 70-93`) twice using `BOOT0_SELF_CHECK` and `BOOT0_TO_BOOT1`.
        - Writes `BOOT1` to `BOOT1_START` (`0x6002_0000`) via `rram.crazy_unsafe_write_slice` (`line 102`) and verifies `BOOT0_TO_BOOT1` (`line 112`).
        - If `#[cfg(feature = "boot0")]` **and** `detect_stepping() == "A0"` (`lines 128-174`), writes `BOOT0` to `BOOT0_START` (`0x6000_0000`), verifies `BOOT0_SELF_CHECK` (`line 148`), and if `boot0` verification fails while `boot1` passed, jumps directly to `boot1` (`line 164`) to allow recovery!
     4. Brings up USB CDC + UF2 mass storage (`lines 179-288`) and reboots on USB disconnect or delay timeout (`lines 263-295`).
4. **Critical `xtask` Build Findings (`VERIFIED FROM SOURCE`):**
   - `xtask/src/builder.rs:1063` compiles loader/updater targets with `--no-default-features` (`builder.rs:748-750`).
   - Therefore `cargo xtask bao1x-boot-updater` builds `boot-updater` **without `boot0` feature** (`xtask/src/main.rs:934-949`), **skipping `boot0` updates completely**. Passing `--loader-feature boot0` explicitly enables `#[cfg(feature = "boot0")]`, which embeds `BOOT0_BIN` (defaulting to `dev.key`-signed `bao1x-boot0.img` unless `--boot0 <path>` is supplied; `xtask/src/main.rs:1082, 1131-1135`).
   - Passing `--loader-feature force-stage` **does nothing until `boot0` itself has `Boot1DeveloperState` support** (`dev` `boot0`). It provides **zero** staging protection on `5397e1b48` `boot0` (`VERIFIED FROM SOURCE`).

---

## 4. A0-Specific Security Analysis

| Protection Layer | A0 Silicon Behavior (`VERIFIED FROM SOURCE`) | A1 Production Silicon (`VERIFIED FROM SOURCE`) | Hardware vs. Software Enforced (`VERIFIED FROM SOURCE` / `INFERRED`) |
|---|---|---|---|
| RRAM `SFR_RRCCR` `SECURITY_MODE` bit 12 (`0x1000` / `0b1111_1100_0000_0000`) | Writable by M-mode software (`boot0/src/main.rs:64`, `audit.rs:46-63`, `boot-updater/src/rram.rs:22-30`) | Hardwired enabled; clearing bit 12 has no effect (`boot0/src/main.rs:64`, `audit.rs:44-46`) | **A0: Software-reconfigurable in M-mode**; **A1: Hardware-enforced** (`VERIFIED FROM SOURCE`) |
| `boot0` RRAM region (`0x6000_0000..0x6002_0000`) write-protect | Enforced only while `SECURITY_MODE` + `Coreuser::protect()` stay active; `boot-updater` clears `SFR_RRCCR = 0x0` (`rram.rs:23`) to patch `boot0` on A0 | Cannot be patched by `boot-updater` (`update.rs:176`: `"Can't patch boot0 on A1 silicon, skipping boot0 update!"`) | **A0: Software/bypassable in M-mode** (`VERIFIED FROM SOURCE`) |
| `Coreuser` LUT & `PROTECT = 1` (`HW_COREUSER_BASE`) | `Coreuser::protect()` locks `MAP_HI_LUT7` / `CONTROL_INVERT_PRIV` (`coreuser.rs:156-165`), **however** A0 `SFR_RRCCR` bypass still exists (`INFERRED`: whether `PROTECT=1` itself has an A0 erratum in silicon is `UNKNOWN` / `REQUIRES PHYSICAL VALIDATION`) | Same `Coreuser` + immutable `SFR_RRCCR` | `Coreuser` register lock is hardware; RRAM security gate behind it is bypassable on A0 (`VERIFIED FROM SOURCE` / `UNKNOWN` errata extent) |
| IFR `ifr_keys` (`0x6040_01A0..0x240`) & CM7/JTAG fuses (`0x6040_0180`) | `audit` confirmed `CM7 & debug confirmed fused off` (`COM6` log L178) | Fused at fab/CP | Hardware fused (`VERIFIED FROM SOURCE`) |
| `boot0` `mutual_distrust()` & `erase_secrets()` | Runs at reset from `0x6000_0000` before `boot1` (`5397_boot0_main.rs` & `dev boot0`) | Same | Enforced by signed/immutable `boot0` (unless A0 `boot0` itself is rewritten with malicious `boot0`) (`VERIFIED FROM SOURCE` / `INFERRED`) |

### Key A0 Consequence
Because A0 allows M-mode software to clear `SFR_RRCCR` (`SECURITY_MODE = 0`), **an attacker with arbitrary M-mode code execution on A0 could overwrite `boot0` (`0x6000_0000`) or bypass RRAM code-area protections** (`VERIFIED FROM SOURCE` from `boot-updater/src/rram.rs:22-30` and `update.rs:128-145`). Additionally, any A0 device running a `dev.key`-signed `boot0` has an outer `boot0` signature reproducible by anyone holding public `devkey/dev.key`. Thus, Dabao A0 **can test and demonstrate the complete logical collateral workflow**, but **only A1 silicon with Baochip-signed `boot0` provides true hardware root-of-trust guarantees**.

---

## 5. `Coreuser` Privilege-Access Analysis

Direct trace of `libs/bao1x-hal/src/coreuser.rs`, `bao1x-boot/boot1/src/secboot.rs`, `libs/bao1x-api/src/offsets.rs`, `libs/bao1x-hal/src/acram.rs`, and `bao1x-boot/boot-updater/src/update.rs` (`VERIFIED FROM SOURCE`):

1. **`Coreuser::set()` (`coreuser.rs:119-153`):**
   - `LUT0..6`: `ASID 1 -> Fw1` (kernel), `ASID 2 -> Fw1` (swapper), **`ASID 3 (TRUSTED_PID) -> Fw0 (TRUSTED_USER)`** (keystore), `ASID 4..7 -> Fw1`.
   - `LUT7`: **`ASID 0 -> Boot1`** (used during `boot1` execution, including `thirdparty_init()`, so `boot1` can initialize slots before sealing).
   - `CONTROL_ENABLE = 1`.
2. **`seal_boot1_keys()` / `Coreuser::protect()` (`secboot.rs:8-24`, `coreuser.rs:156-170`):**
   - Called inside `boot1::secboot::try_boot()` (`line 142`) **immediately before** jumping to either `LOADER_START` or `BAREMETAL_START`.
   - Remaps `LUT7`: **`ASID 0 -> Fw1 (LEAST_TRUSTED_USER)`**.
   - Sets **`CONTROL_INVERT_PRIV = 1`** (`"invert sense for Xous mode - User process 3 is trusted, the kernel is not!"`, `coreuser.rs:163-164`; `"inverts mm sense, which means you must enter a virtual memory user state to access sealed keys"`, `secboot.rs:17-18`).
   - Writes **`PROTECT = 1`** (locks `Coreuser` LUT/control until reset) and writes `SECURITY_MODE` to `SFR_RRCCR`.
3. **Partition Access Enforcement on ACRAM Slots (`offsets.rs:204-258`, `offsets/common.rs:382-389`, `acram.rs:322, 349-358`):**
   - `SlotManager::new()` in `no-std` sets software `user_id = Fw0` (`acram.rs:322`), **but hardware enforces the actual `CoreuserId`** (`offsets.rs:260-263`).
   - `COLLATERAL_SECRET` (`261..264`) and `COLLATERAL_ERASURE_ALIAS` (`261..265`) have `PartitionAccess::Fw0` (`RwPerms::ReadWrite`).
   - `COLLATERAL_PUBLIC` (`264`) and `BOOT1_RECEIPT_SLOTS` (`265..=268`) have `PartitionAccess::Open`.
4. **Can our existing C99 baremetal runtime access `COLLATERAL_SECRET` safely after `seal_boot1_keys()`?**
   - **No, not in standard baremetal execution (`INFERRED` + `REQUIRES PHYSICAL VALIDATION`):**
     - Baremetal starts in M-mode with `satp = 0` (`ASID = 0`). After `seal_boot1_keys()`, `ASID 0` maps to `Fw1` and `CONTROL_INVERT_PRIV = 1`. Standard M-mode reads to `COLLATERAL_SECRET` (`Fw0`) are therefore denied by ACRAM hardware (`audit.rs:315`: reads `0` / denied).
     - `boot-updater/src/update.rs:205-229` contains a commented-out red-team snippet `enter_supervisor_asid3()` (`mstatus.MPP = 01 (Supervisor)`, `satp = 0x00C0_0000 (ASID=3)`, `mret`) — **which is explicitly NOT production-supported**, sets `Supervisor` rather than `User` mode (leaving open whether `CONTROL_INVERT_PRIV = 1` admits `S-mode` vs only `U-mode`, matching `coreuser.rs:163`), and in a single-image baremetal firmware **offers zero privilege isolation anyway** (`coreuser.rs:84-95`: arbitrary M-mode code can forge `ASID = 3` at will, so a "minimal trusted service" linked into the same baremetal binary provides no real isolation boundary!).

---

## 6. Comparison of the Three Runtime Architectures

| Criterion | Arch 1: Pure C99 Baremetal (`dabao-sdk` / `baremetal`) | Arch 2: C99 Baremetal + Minimal Trusted Service (`ASID 3` trampoline / PMP?) | Arch 3: C99 Engine Hosted by Xous + Dedicated `keystore` (`PID 3`) |
|---|---|---|---|
| **Required Privilege Level** | Machine mode (`M-mode`) (`VERIFIED FROM SOURCE`) | `M-mode` engine + `U-mode`/`S-mode` `ASID 3` switch (`enter_supervisor_asid3` is commented test code in `update.rs:211-228`) (`VERIFIED FROM SOURCE` / `UNKNOWN` S-vs-U exact HW gate) | `xous-kernel` (`S-mode`, `ASID 1` = `Fw1`), `keystore` (`U-mode`, `PID/ASID 3` = `Fw0`), PALIMPSEST detached app (`U-mode`, `PID >= 4` = `Fw1`) (`VERIFIED FROM SOURCE`) |
| **Required ASID** | `0` (`satp = 0` -> `Fw1`) (`VERIFIED FROM SOURCE`) | `0` for engine, forged `3` for trampoline (`INFERRED`) | `3` reserved exclusively for `keystore` (`xtask/src/main.rs:1023-1025`) (`VERIFIED FROM SOURCE`) |
| **Collateral (`Fw0`) Access Possible?** | **No** (`Fw1` blocked from `261..263`) (`INFERRED`) | **Unverified / Risky** (`REQUIRES PHYSICAL VALIDATION` — `S-mode` vs `U-mode` with `CONTROL_INVERT_PRIV=1` untested) | **Yes** (`services/keystore` runs at `PID 3`, `coreuser.rs:74, 126`) (`VERIFIED FROM SOURCE`) |
| **Supported Upstream?** | **Yes** (`bao1x-baremetal-dabao` in `xtask`, `signing` works) (`VERIFIED FROM SOURCE`) | **No** (no upstream baremetal `ASID 3` service exists) (`VERIFIED FROM SOURCE`) | **Yes** (`dabao` Xous + `keystore` at PID 3 + detached apps in `apps-dabao/`) (`VERIFIED FROM SOURCE`) |
| **Physical Validation Needed?** | Only for baremetal peripherals (`TRNG`/`USB`/`RRAM`) | **Yes** (`ASID 3` + `CONTROL_INVERT_PRIV` + PMP behavior) | **Yes** (patched `keystore` `COLLATERAL_SECRET` KDF + `boot1` upgrade on A0) |
| **Security Trade-offs** | **Zero** collateral confidentiality (`COLLATERAL_SECRET` unreachable; any `Open` key slot readable by any developer image) (`INFERRED`) | **Illusory isolation:** M-mode C99 engine can always enter `ASID 3` or touch `SFR_RRCCR` on A0, giving no boundary between engine & secret (`VERIFIED FROM SOURCE` comment `coreuser.rs:90-93`) | **Real OS process isolation** (`Coreuser` locks out kernel & apps from `Fw0`; `keystore` never exposes raw `COLLATERAL_SECRET`, only `wrap_key`/`aes_op` IPC; still limited by A0 `SFR_RRCCR` erratum at physical/M-mode layer) (`VERIFIED FROM SOURCE`) |
| **Integration Complexity** | **Low** (pure C99 + `dabao-sdk` link script + custom `boot1`) | **High & Fragile** (custom RV32 context/PMP/CSR switching + unverified trap/IRQ safety) | **Moderate** (needs `xous-core` Rust build + small `keystore` KDF patch + thin Rust FFI `pal_hal_t` shim calling existing `c_runtime/src/*.c`) (`VERIFIED FROM SOURCE`) |

---

## 7. Proposed Theoretical Upgrade Sequence (Do Not Execute)

**Precondition Blockers:** Must first confirm `v0.10.0-61-g5397e1b48` `boot0` upgrade policy (`Question 1`, Section 9) and exact target architecture (`Option A` vs `Option B`).

### Stage 1 — Prepare PALIMPSEST-Owned Signing Keys
- **Artifacts:** Offline Ed25519 keypairs `pal_k0.pem` (active), `pal_k1.pem` (standby rotation), optional FIDO2 `pal_k2` + optional SLH-DSA-128-24 PQ key. Stored strictly offline outside Git.
- **Preconditions:** None (host-only). Never derive any secret from `devkey/dev.key`.
- **Failure Modes / Recovery:** Key loss before signing -> regenerate offline. Key leak -> must rotate `boot1` manifest (destroys collateral once deployed).

### Stage 2 — Build Third-Party `boot1` (`thirdparty`)
- **Artifacts:** `bao1x-boot1.elf` / `bao1x-boot1-presign.img` (`cargo xtask bao1x-boot1` configured with `--features thirdparty` and PALIMPSEST's `pal_k0..pal_k2` embedded in `sealed_data.pubkeys[0..2]`, `pubkeys[3] != DEV_PUBKEY`).
- **Preconditions:** Rust RV32 toolchain (`xous-core` `dev` / `v0.10.2+`).
- **State Transitions:** None (host build). Verify `SIGBLOCK_LEN = 768` + `StaticsInRom = 256` (`_start` at `0x6002_0400`) + 3856B PQ space + 128B appendix space.

### Stage 3 — Outer-Sign `boot1`
- **Artifacts:** `bao1x-boot1.img` outer-signed by `devkey/dev.key` (`slot 3` of `boot0`, or Baochip-signed if pursuing formal Baochip ceremony later), `FunctionCode::Boot1` (`2`), `anti_rollback` >= current `BOOT1_ANTI_ROLLBACK` (`anti-rollback.hjson` = `2`).
- **Failure Modes:** Wrong `function_code` or revoked slot -> rejected by `boot0` (`validate_image` fails). Fix and rebuild offline.

### Stage 4 — Countersign `boot1`'s Manifest
- **Artifacts:** `bao1x-boot1.img` (updated `SignatureAppendixInFlash`) + `bao1x-boot1.uf2` via:
  `cargo run --release --bin fido-signer -- -f <bao1x-boot1.img> --countersign --countersign-pem <pal_k0.pem>` (`README-baochip.md:225`, `countersign.rs`).
- **Preconditions:** Image must include the full `SIGNATURE_PQ_LENGTH` (`3856` bytes) before the 128-byte appendix (`countersign.rs:27-31, 115-120`). `fido-signer` must report slot `0` (NOT slot `3`!).

### Stage 5 — Offline Validation of Image Structure & Signatures
- **Artifacts:** `signing/image-checker` + offline script verifying: (a) `magic == "yumyBao3"`, (b) `_jal_instruction` jumps `+0x300` -> `StaticsInRom::jump_instruction` jumps `+0x100`, (c) zero matches between `boot1` `pubkeys[0..4]` and `BAO1/BAO2/BETA/DEV_PUBKEY`, (d) outer `dev.key` Ed25519ph sig passes, (e) appendix `manifest_sig` verifies against `pubkeys[0]` over `Sha512(signature)` (`aad_len == 0`), (f) no unexpected `oem-baosec-lite` feature on Dabao.

### Stage 6 — Update `boot1` (and `boot0` if Upgrading from `v0.10.0`) via Compatible `boot-updater`
- **Artifacts:** `boot-updater.uf2` (`cargo xtask bao1x-boot-updater` with `--boot1 <palimpsest-boot1.img>` — plus `--loader-feature boot0` ONLY if maintainer confirms `dev.key`-signed `dev` `boot0` update is safe on `v0.10.0` A0, or using an official Baochip `v0.10.2+` `boot0` binary via `--boot0 <official-boot0.img>`!).
- **Expected State Transitions:**
  1. `5397` `boot1` writes `boot-updater.uf2` to `0x6006_0000`; `boot` triggers `boot1 -> boot-updater` (`DEVELOPER_MODE` becomes `!= 0`, factory `KEY_SLOTS` erased).
  2. `boot-updater` writes `BOOT1_START` (`0x6002_0000`) (and `BOOT0_START` if `boot0` feature enabled).
  3. On reset into new `boot0` + `thirdparty` `boot1`: `boot0::mutual_distrust()` sees disjoint manifest + valid slot-0 countersignature (`check_counter_sig == TRUE`), updates `BOOT1_RECEIPT_SLOTS`, increments `BOOT1_PUBKEY_FAIL`, runs `thirdparty_init()` -> sets `OEM_MODE != 0`, generates TRNG collateral in `261..=264`, and locks `261..263` ACLs to `Fw0`.

### Stage 7 — Verify Collateral Initialization (`boot1` REPL)
- **Preconditions:** Board reaches new `boot1` USB CDC console (`bootwait` active).
- **Expected Output (`audit`):** `OEM_MODE != 0` (`== THIRD PARTY MODE ACTIVE ==`), `Collateral is set`, `Collateral evidence: Ok([...])` non-zero and non-`0x03`, `Boot1 receipts OK`, `Stepping is: A0`, `Boot1: key 3/3 (dev )` (or `bao1` if Baochip-signed).

### Stage 8 — Build, Sign, and Boot PALIMPSEST-Signed Runtime
- **Artifacts:** Downstream Xous `loader.uf2`, `xous.uf2`, `apps.uf2` (or `baremetal` `.uf2`) signed with `pal_k0.pem` (`slot 0`), NO `DEV_PUBKEY` in `loader`/`app` manifests.
- **Expected State Transitions:** `boot1` validates `LOADER_TO_BAREMETAL_OR_LOADER` via `pal_k0`, seals `Coreuser::protect()`, and launches PALIMPSEST; subsequent boots preserve `COLLATERAL_SECRET` across power cycles unless `boot1`'s manifest changes.

---

## 8. Failure and Recovery Analysis

| Failure Point | Root Cause / Scenario | State Left on Chip (`VERIFIED FROM SOURCE` / `INFERRED`) | Recovery Possible on Dabao A0? |
|---|---|---|---|
| **Mid-write power loss during `BOOT0` update (`0x6000_0000`)** | USB unplug / brownout during `update.rs:138` (`--loader-feature boot0`) | Partial/corrupt `boot0` at CPU reset vector; CM7/JTAG fused off | **NO — Permanent Brick.** No ROM stage exists before `boot0` (`VERIFIED FROM SOURCE`). |
| **`boot0` written cleanly, fails `BOOT0_SELF_CHECK`** | Mismatched `boot0` signature/refkeys after `update.rs:138` | `update.rs:158-165` jumps directly to newly verified `boot1` | **Partial (volatile session only):** `boot1` REPL runs so user could re-flash a fixed `boot-updater.uf2`; if reset before fixing `boot0`, reset vector is invalid -> Brick (`VERIFIED FROM SOURCE`). |
| **Mid-write power loss during `BOOT1` update (`0x6002_0000`)** | Power loss inside `update.rs:102` while `5397` `boot0` is still intact | `BOOT0_TO_BOOT1` fails; `5397` `boot0` (`AltBootCoding::PrimaryPartition`) falls back to `BOOT0_TO_ALTBOOT1` (`0x6006_0000`), which holds `boot-updater` (`Baremetal = 6`) (`5397_boot0_main.rs:327`, `pubkeys/mod.rs`) | **YES — Recoverable.** `boot-updater` boots from `0x6006_0000`, retries `BOOT1` flash (`main.rs:165`), and exposes USB MSC/REPL (`VERIFIED FROM SOURCE`). |
| **New `boot1` passes `BOOT0_TO_BOOT1` under `5397` `boot0`, then hangs/crashes** | Bad `boot1` code/clocks/USB, **before** upgrading `boot0` | `5397` `boot0` has **no `Boot1DeveloperState`**, so it unconditionally jumps into broken `boot1` (`5397_boot0_main.rs:364`) | **NO — Permanent Brick** (unless `boot1` still boots `altboot1` somehow, which hangs if `boot1` crashes early) (`VERIFIED FROM SOURCE`). |
| **New `boot1` hangs/crashes AFTER `dev` `boot0` is already active & `force-stage` used** | Bad `boot1` staged with `force-stage` on `v0.10.2+` `boot0` | First reset transitions `Boot1DeveloperState` `Staged -> Attempted`; second reset transitions `Attempted -> Bad` and falls back to `BOOT0_TO_ALTBOOT1` (`boot-updater`) (`boot0/src/main.rs:201-227`) | **YES — Recoverable** by resetting and flashing a repaired `boot1` via `boot-updater` (`VERIFIED FROM SOURCE`). |
| **Forgot `--countersign` (or signed with slot 3) on `thirdparty` `boot1`** | Booted under `dev` `boot0` without valid appendix | `boot0` allows boot (`boot0/src/main.rs:368-388`) and calls `erase_collateral()` | **YES** — board still boots `boot1`; countersign properly and re-flash (prior collateral is lost, fresh TRNG collateral generated) (`VERIFIED FROM SOURCE`). |
| **Flashed `oem-baosec-lite` `boot1` onto Dabao** | Forgot `--no-default-features` or wrong `xtask` target (`bao1x-boot1-lite`) | `boot1/src/main.rs:84-93` irreversibly increments `BoardTypeCoding` to `Oem` and runs Baosec PMIC/OLED init (`bao1x.rs:380-474`)! | **Severe risk (`VERIFIED FROM SOURCE`)**: `PMIC` fails and falls back to `Dabao` (`bao1x.rs:416-431`), but `BoardTypeCoding` requires OWC increments back to `Dabao` via `boardtype dabao`. Always verify no `oem-baosec-lite` on Dabao! |
| **Subsequent flash of `bao1`-signed `boot1` or un-countersigned `boot1`** | Swap/downgrade test or accidental re-flash | `boot0::mutual_distrust()` erases `COLLATERAL_*` to `0x03` | Board stays bootable; **all prior `COLLATERAL_SECRET`-encrypted checkpoints are permanently unrecoverable** (`VERIFIED FROM SOURCE`). |

---

## 9. Unresolved Questions for Baochip Maintainers

1. **Pre-v0.10.2 (`v0.10.0-61-g5397e1b48`) Dabao A0 `boot0` Upgrade Path (`UNKNOWN`):**
   Does a factory `v0.10.0-61-g5397e1b48` Dabao A0 require updating `boot0` first (or simultaneously via `--loader-feature boot0`) to gain `Boot1DeveloperState`, `check_counter_sig()`, `COLLATERAL_PUBLIC`, and PR `#945`? If yes, is there a `bao1`-signed `v0.10.2+` `boot0` binary available for Dabao A0, or is `dev.key`-signed `bao1x-boot0.img` the only community path on A0?
2. **`xtask` `bao1x-boot-updater` Omission of `boot0` (`VERIFIED FROM SOURCE`, intent `UNKNOWN`):**
   `xtask/src/main.rs:934-949` calls `is_updater(true, true)` on `bao1x-boot-updater` (Dabao) without `.add_loader_feature("boot0")`, unlike `bao1x-boot-updater-lite` (`line 922`). Is that intentional (leaving `boot0` untouched on Dabao), and if so, should `v0.10.0` Dabaos pass `--loader-feature boot0` when upgrading?
3. **Passing `thirdparty` Feature cleanly via `xtask` (`UNKNOWN` without modifying `xtask`):**
   `bao1x-boot/boot1/Cargo.toml:58` defines `thirdparty = []`, but `xtask/src/main.rs:840-854` (`bao1x-boot1`) only checks `--thirdparty-test` (`--fake-pubkeys`) and uses `self.loader_features`; does `cargo xtask bao1x-boot1 --loader-feature thirdparty` cleanly enable `thirdparty_init()`? (Appears yes from `builder.rs:1059` — verify before building.)
4. **Dabao `services/keystore` + `COLLATERAL_SECRET` Integration (`VERIFIED FROM SOURCE` gap):**
   Upstream `services/keystore/src/platform/baosec/store.rs:146-175` checks `is_collateral_erased()` and omits `COLLATERAL_SECRET` from `derive_master_key()`. Is there a canonical upstream feature flag or reference patch for third-party `keystore` builds to incorporate `COLLATERAL_SECRET` (`261..263`)?
5. **Hardware Errata on A0 `Coreuser` (`REQUIRES PHYSICAL VALIDATION`):**
   Beyond `SFR_RRCCR` bit 12 being clearable in M-mode (`boot0/src/main.rs:64`), are there any A0 silicon errata on `Coreuser` `PROTECT = 1`, `CONTROL_INVERT_PRIV = 1`, or `ACRAM` slot ACLs?

---

## 10. Final Recommendation

Compare the three candidate PALIMPSEST runtime paths from **Investigation E**:

- **Option A — Pure C99 Baremetal Runtime (`dabao-sdk` / `baremetal`) with No Collateral-Backed Secret Storage:**
  - *Pros:* Zero rewrite; runs our verified freestanding C99 engine directly; does **not** require `xous-core` OS services; simplest path for bare-silicon execution/timing/RRAM experiments.
  - *Cons:* `COLLATERAL_SECRET` (`Fw0`) is hardware-inaccessible after `boot1::seal_boot1_keys()`. **Cannot** enforce mutual-distrust secret destruction across firmware swaps (`Open` RRAM slots are readable by any signed/developer image). Note also: on A0 silicon, M-mode baremetal could clear `SFR_RRCCR` anyway.
- **Option B — C99 Runtime Hosted Inside a Xous Detached App + Patched `services/keystore` (`PID 3`):** *(Recommended for collateral-backed security)*
  - *Pros:*
    1. **Zero rewrite of PALIMPSEST's audited C99 engine:** `c_runtime/src/*.c` already compiles cleanly as `-std=c99 -ffreestanding -march=rv32imac_zicsr_zifencei -mabi=ilp32` (`build_rv32.ps1:25-30`) and abstracts all OS/hardware I/O through `pal_hal_t` (`pal_hal.h:30-49`). A thin Rust Xous detached app links the C99 object library via FFI (`cc` crate) and implements `pal_hal_t` callbacks over Xous IPC!
    2. **Only upstream-supported way to isolate `COLLATERAL_SECRET` (`Fw0`):** `xous-kernel` enforces `ASID 3 == keystore (PID 3)` (`Fw0`) while user detached apps (`PID >= 4`) and even the kernel (`ASID 1`) stay `Fw1`. `keystore` wraps/derives `K_ckpt` from `COLLATERAL_SECRET || UUID` without ever exposing raw collateral bytes to the app or RRAM.
    3. **Decouples OS/boot updates from evolution updates:** Once `loader.uf2` and `xous.uf2` are installed, PALIMPSEST updates ship solely as signed `apps.uf2` (`0x6030_0000`).
  - *Cons:* Requires upgrading the Dabao A0 boot chain to `dev` (`v0.10.2+`) `thirdparty` `boot1` (and resolving Question #1 on `boot0`), adding `COLLATERAL_SECRET` mixing to `services/keystore`, and accepting that **A0** silicon itself still has the `SFR_RRCCR` M-mode erratum (physical-attacker boundary requires A1).
- **Option C — Full Xous Application Rewrite in Rust:**
  - *Pros:* Pure Rust throughout Xous userland.
  - *Cons:* Unnecessary cost and regression risk — discards or duplicates our 17-module, differential-tested, RV32-verified C99 simulation/interpreter/conformance runtime with **no additional security benefit** over Option B (process boundary and `keystore` `PID 3` trust model are identical!).

### Concrete Engineering Decision
1. **Maintain strict hardware hold (`DISCONNECTED`, untouched)** until Maintainer Question #1 (`v0.10.0-61-g5397e1b48` `boot0` upgrade path and `bao1`-signed vs `dev.key`-signed `boot0` guidance) is answered, because `5397` `boot0` lacks `Boot1DeveloperState` (`force-stage`) and `check_counter_sig()`.
2. **Adopt Option B (C99 FFI inside a Xous Dabao detached app + patched `services/keystore` at PID 3)** as the target security architecture for PALIMPSEST if collateral-backed checkpoint encryption/authentication is a hard requirement; **use Option A (pure C99 baremetal)** only if the project explicitly scopes Dabao A0 hardware testing to *unencrypted* substrate execution experiments without secret-key guarantees. **Reject Option C** (unjustified rewrite).
3. Integrate **AEAD (`AES-256-GCM-SIV` / `AES-256-GCM`)** over `pal_checkpoint.h`'s existing dual-slot 32-byte-page crash-consistent checkpoint layout using a key wrapped/derived from `COLLATERAL_SECRET + UUID` (Option B), **never** from `devkey/` or `COLLATERAL_PUBLIC`.
