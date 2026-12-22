# PALIMPSEST M3.2.1 — RRAM Ownership Lifecycle and Isolation Audit

**Upstream Reference Repository:** `betrusted-io/xous-core`  
**Inspected Commit:** `9d0e861` (`dev` branch, read-only sparse checkout; zero modifications)  
**Target Architecture:** Baochip-1x / Dabao A0 (`board-dabao`, RV32 Xous)  
**Audited Region:** Reserved RRAM storage `0x6039_9000..0x603D_A000` (65 pages = 266,240 bytes: `0x6039_9000..0x6039_A000` reservation page + `0x6039_A000..0x603D_A000` 64 checkpoint pages)  
**Hardware State:** Physical Dabao A0 disconnected; audit is 100% source-based (`xous-core` `9d0e861` + PALIMPSEST M3.0–M3.2.0 baseline docs).

---

## 1. Verdict

**`CONDITIONALLY VERIFIED`**

Exclusive `PID 3` (`keystore`) ownership of `[0x6039_9000..0x603D_A000)`, the RRAM controller registers (`HW_RRC_BASE`), and the RRAM completion interrupt (`IRQARRAY11`) holds **only conditionally** in unmodified upstream `xous-core` (`9d0e861`).

Specifically:
1. **Verified while `PID 3` stays alive without unmapping:** The kernel's `EXTRA_ALLOCATIONS` table (`Option<PID>` per 4 KiB extra-region page) prevents any other process from calling `SysCall::MapMemory` on already-claimed RRAM or RRC pages (`Error::MemoryInUse`), `interrupt_claim` prevents claiming an already-owned IRQ (`Error::InterruptInUse`), and `SystemServices::create_process` permanently blocks re-allocating `PID 3` (`ASID 3`) on `bao1x` targets.
2. **Condition failing upon `PID 3` termination or malformed IPC:** If `PID 3` panics or terminates, `Process::terminate` invokes `MemoryManager::release_all_memory_for_process(PID 3)` and `release_interrupts_for_pid(PID 3)`, resetting `EXTRA_ALLOCATIONS` for `[0x6039_9000..0x603D_A000)` and `HW_RRC_BASE` back to `None` and freeing `IRQARRAY11`. Although `PID 3` (`ASID 3`) cannot be reused, **any other surviving or newly spawned `Fw1` user process (`PID >= 4`) can subsequently claim the freed RRAM storage pages, `HW_RRC_BASE`, and `IRQARRAY11`** to inspect ciphertext or overwrite/corrupt reservation and checkpoint state. Existing upstream `keystore` IPC handlers expose client-triggerable `.unwrap()` / `panic!()` paths that reach `terminate_process(3)`.
3. **Unenforced detached-app build boundary:** `xtask` (`create_detached_image`) and `xous-app-uf2` do not enforce an upper address limit before `0x6039_9000` inside `APP_RRAM`. Oversized `IniF` images overlap `[0x6039_9000..0x603D_A000)` and are mapped into the detached app's PID by the loader before `keystore` claims them.
4. **Latent aliasing-unmap bug in kernel:** `MemoryManager::claim_release_move` permits `allow_alias = true` for non-peripheral extra regions (`mem.rs:1076-1078`) with a comment stating unmapping is not allowed, yet `MemoryManager::unmap_page` (`mem.rs:805-816`) unconditionally calls `release_page(phys, pid)`, which sets `EXTRA_ALLOCATIONS` to `None` even if another virtual alias remains mapped in `PID 3`.

Because of (2), (3), and (4), M3.2.2 cannot rely on stock `keystore` unmodified as an unconditional trust boundary; it must enforce a strict hardening checklist (panic-free PALIMPSEST/keystore IPC parsing, no unmapping/aliasing of RRAM pages, startup claim verification, build-time size enforcement below `0x6039_9000`, and ideally kernel-side non-release of `PID 3` sensitive extra allocations or halt-on-`PID 3`-exit).

---

## 2. Exact Source References (`betrusted-io/xous-core` @ `9d0e861`)

| Component / Topic | File Path & Lines | Exact Symbol(s) & Observed Behavior |
|---|---|---|
| **Dabao RRAM partition & data slots** | `libs/bao1x-api/src/offsets/dabao.rs:25-27` | `APP_RRAM_OFFSET = 0x30_0000`, `APP_RRAM_START = 0x6000_0000 + 0x30_0000 - SIGBLOCK_LEN` (`0x602F_FD00`), `APP_RRAM_LEN = 0xD_A000 + SIGBLOCK_LEN` (`0xD_A300` = `893,696 B`). End-exclusive boundary: `0x602F_FD00 + 0xD_A300 = 0x603D_A000`. |
| **Signature block & common offsets** | `libs/bao1x-api/src/signatures.rs:6`; `libs/bao1x-api/src/offsets/common.rs:8-16`; `libs/bao1x-api/src/offsets.rs:80-86` | `SIGBLOCK_LEN = 768` (`0x300`). `BOOT0_START = 0x6000_0000`, `BOOT1_START = 0x6002_0000`, `LOADER_START = 0x6006_0000`, `KERNEL_START = 0x600A_0000 - 0x300` (`0x6009_FD00`), `RRAM_STORAGE_LEN = 0x3D_A000` (so RRAM array ends at `0x603D_A000`), `ACRAM_DATASLOT_START = 0x603D_C000`, `DATA_SLOT_START = 0x603E_0000`. |
| **Image creation (`MREx` extra regions)** | `tools/src/bin/xous-create-image.rs:35-100` | `csr_to_config` includes every non-`sram` hardware memory region (including `reram` and MMIO) in `ram_config.regions`, aligned to 4 KiB pages, serialized into kernel arg tag `MREx`. |
| **Detached app build & UF2 packing** | `xtask/src/builder.rs:1530-1597`; `tools/src/bin/xous-create-detached-app.rs:1-88`; `tools/src/bin/xous-app-uf2.rs:128-230` | `create_detached_image` passes `--detached-offset (APP_RRAM_START - KERNEL_START)` to `xous-create-detached-app` (`IniF`). `xous-app-uf2` signs and emits `apps.uf2` anchored at `APP_RRAM_START` (`0x602F_FD00`). Note: `builder.rs:1597` contains an upstream bug returning `app-presign.img` instead of signed output, and **neither tool checks that the detached app ends before `0x6039_9000`**. |
| **`board-dabao` boot service table & PID assignment** | `xtask/src/main.rs:1007-1046`; `loader/src/phase2.rs:1-160`; `kernel/src/services.rs:367-468` | `bao_rram_pkgs = ["xous-ticktimer", "keystore", "xous-log", "xous-names", "usb-bao1x", "bao1x-hal-service"]` compiled with `board-dabao`. `loader` assigns `PID 1` to kernel and starts user PIDs at `pid = 2`, incrementing once per `IniE`/`IniF` entry -> `PID 2 = xous-ticktimer`, **`PID 3 = keystore`**. `loader/src/phase1.rs:410-445` and `loader/src/main.rs:922-932` read detached `IniF` args from `APP_RRAM_START + SIGBLOCK_LEN` (`0x6030_0000`). |
| **`IniF` XIP mapping in loader** | `loader/src/minielf.rs:321-397`; `loader/src/bootconfig.rs:160-238` | `IniF` read-only/executable code & rodata pages are mapped directly at physical RRAM addresses via `allocator.map_page(..., flag_defaults, pid)` (`R|X`), recording ownership in `extra_page_tracker` (`XPT`) via `change_owner` / `change_owner_tracking`. Writable data sections are copied to SRAM. |
| **Kernel `EXTRA_REGIONS` & `EXTRA_ALLOCATIONS`** | `kernel/src/mem.rs:75-77, 212-249` | `init_from_memory` parses `MREx` into `EXTRA_REGIONS: &[MemoryRangeExtra]` and initializes `EXTRA_ALLOCATIONS: &mut [Option<PID>]` from the loader's `XPT`. Every 4 KiB page in `reram` (`0x6000_0000..`) has one `Option<PID>` slot. |
| **`MapMemory` syscall & RRAM skip-zeroing** | `kernel/src/syscall.rs:880-901` | `SysCall::MapMemory` calls `mm.map_range(...)` then `arch::mem::hand_page_to_user`. Zero-clearing is skipped when `!mm.is_main_memory(phys_ptr)`, preserving existing RRAM contents on map. |
| **Page claiming, aliasing & `is_peripheral_ram`** | `kernel/src/mem.rs:607-612, 907-1094` | `is_peripheral_ram` returns `true` only for `HW_IFRAM0_MEM .. + HW_IFRAM0_MEM_LEN + HW_IFRAM1_MEM_LEN` (so `false` for RRAM). `claim_release_move` sets `allow_alias = true` (`mem.rs:1075-1079`). In `action_inner` (`L942-955`): if `owner == Some(pid)` and `allow_alias`, logs `WARN: aliasing physical address ...` and succeeds; if `owner == Some(other_pid)`, returns `Err(Error::MemoryInUse)`. |
| **`UnmapMemory` & comment contradiction** | `kernel/src/syscall.rs:902-920`; `kernel/src/mem.rs:805-816, 971-973, 1076-1078`; `kernel/src/arch/riscv/mem.rs:837-845` | `unmap_page_inner` zeroes the SV32 PTE and flushes MMU without checking region type. `MemoryManager::unmap_page` unconditionally calls `self.release_page(phys as *mut usize, pid).ok()`, which invokes `action_inner(..., ClaimReleaseMove::Release)` and sets `*owner_addr = None` — **contradicting** the comment at `mem.rs:1076-1077` (`"aliasing is allowed, however, unmapping is NOT allowed"`). |
| **Process termination & resource cleanup** | `kernel/src/syscall.rs:1107-1113`; `kernel/src/arch/riscv/irq.rs:517-569`; `kernel/src/services.rs:266-283, 2209-2270`; `kernel/src/arch/riscv/process.rs:522-530` | Unhandled user exceptions (`irq.rs:561`, non-`gdb-stub` dabao build) and `SysCall::TerminateProcess` invoke `SystemServices::terminate_process(pid)`: tombstones IPC connections (`connection_map`), deletes server entries (`*server = None`), calls `mm.release_all_memory_for_process(pid)`, calls `irq::release_interrupts_for_pid(pid)` (`kernel/src/irq.rs:110-121`), clears `PROCESS_TABLE.table[pid - 1] = false`, and sets `process.state = ProcessState::Free`. |
| **`release_all_memory_for_process`** | `kernel/src/mem.rs:1146-1192` | Specifically `L1177-1192`: iterates `EXTRA_ALLOCATIONS` for `idx, owner`; for every entry where `*owner == Some(_pid)` and `!page_is_lent(phys_addr)`, **sets `*owner = None`**, returning those physical extra-region pages to the unallocated pool. |
| **PID 3 anti-reuse guard** | `kernel/src/services.rs:473-509` (specifically `L491-498`) | Under `#[cfg(feature = "bao1x")]`, `if idx + 1 == 3 { continue; }` permanently forbids `create_process` from re-allocating `PID 3`, sealing off `ASID 3` impersonation if `keystore` crashes. Kernel has no automatic keystore respawn mechanism. |
| **`keystore` RRAM ownership & crash surface** | `services/keystore/Cargo.toml:139-146`; `services/keystore/src/main.rs:25`; `services/keystore/src/platform/baosec/server.rs:14, 46, 56, 120, 171, 205` | `board-dabao` enables `"app-keys"` and leaves `# "bao1x-hal/security"` commented out. `keystore` registers `_Keystore server_` with unlimited clients (`None`), creates `Reram::new()` mapping `HW_RERAM_MEM`, `HW_RRC_BASE`, and `IRQARRAY11` (`libs/bao1x-hal/src/rram.rs:122, 215-226, 391-415`). Upstream handlers in `server.rs` call `.unwrap()` on `Buffer::to_original` (`L46, 56, 171, 205`) and `panic!` on `Bootwait` error (`L120`). |
| **`Coreuser` ASID-to-partition hardware mapping** | `libs/bao1x-hal/src/coreuser.rs:6-171`; `loader/src/platform/bao1x/bao1x.rs:296-326`; `libs/bao1x-hal/src/acram.rs:317-324` | `TRUSTED_PID = 3`, `TRUSTED_USER = CoreuserId::Fw0`, `LEAST_TRUSTED_USER = CoreuserId::Fw1`. Note comment `coreuser.rs:77-81`: hard-wired main-array wafer-probe R/W control is primarily used to write-protect `boot0`; key/data slot ACLs (`DATA_SLOT_START`) are gated dynamically by `Coreuser` ASID lookup. Note `loader`'s `coreuser_config()` is `#[cfg(all(feature = "verilator-only", not(feature = "bao1x-mpw")))]` and `keystore` on `board-dabao` comments out `bao1x-hal/security` — hardware Coreuser setup relies on `boot0`/`boot1` prior to loader (uninspected outside `xous-core` / `REQUIRES PHYSICAL VALIDATION`). |

---

## 3. Ownership Lifecycle Diagram

```mermaid
flowchart TD
    Boot["1. Cold Boot / Boot1<br/>Validates kernel + apps.uf2 (if detached)<br/>Enters Loader"] --> Loader["2. Loader (Phase 1 & 2)<br/>PID 1 = kernel, PID 2 = ticktimer, PID 3 = keystore<br/>Maps IniF XIP RRAM pages (&lt; 0x6039_9000?) into XPT<br/>Initializes MREx + extra_page_tracker (XPT)"]
    Loader --> KernelInit["3. Kernel Init<br/>MemoryManager::init_from_memory<br/>Populates EXTRA_REGIONS & EXTRA_ALLOCATIONS[Option&lt;PID&gt;]"]
    KernelInit --> PID3Claim["4. Keystore (PID 3) Boot Init (BEFORE untrusted clients)<br/>Maps [0x6039_9000..0x603D_A000) via Reram::add_range / MapMemory<br/>Maps HW_RRC_BASE + Claims IRQARRAY11_IRQ"]
    PID3Claim --> NormalOps["5. Normal Steady State (Exclusive Ownership Active)<br/>EXTRA_ALLOCATIONS[0x6039_9000..0x603D_A000] == Some(3)<br/>Cross-PID MapMemory -> Err(MemoryInUse)<br/>Cross-PID IRQARRAY11 claim -> Err(InterruptInUse)<br/>Only PID 3 writes via RRC_CR_WRITE_CMD | SECURITY_MODE"]
    NormalOps -->|"Client sends malformed rkyv IPC OR internal panic!"| PanicTrap["6A. PID 3 Unhandled Exception / Panic<br/>kernel arch/riscv/irq.rs:561 -> terminate_process(3)"]
    NormalOps -->|"Explicit SysCall::TerminateProcess"| ExitTrap["6B. PID 3 Voluntary Exit<br/>kernel syscall.rs:1109 -> terminate_process(3)"]
    PanicTrap --> Teardown["7. Kernel Process Destruction (services.rs:266-283)<br/>- Delete _Keystore server_, tombstone client CIDs<br/>- release_all_memory_for_process(3) -> sets EXTRA_ALLOCATIONS = None<br/>- release_interrupts_for_pid(3) -> frees IRQARRAY11_IRQ<br/>- destroy(3) frees PROCESS_TABLE[2]"]
    ExitTrap --> Teardown
    Teardown --> SplitOutcome{"8. Post-Termination Security State"}
    SplitOutcome -->|"create_process() called"| PID3Blocked["ASID 3 / PID 3 Protected:<br/>services.rs:491-498 blocks PID 3 reuse forever.<br/>Keystore never auto-restarts without reboot."]
    SplitOutcome -->|"Surviving PID >= 4 calls MapMemory"| HijackGap["EXPOSED RRAM OWNERSHIP GAP:<br/>PID >= 4 can now claim freed [0x6039_9000..0x603D_A000),<br/>HW_RRC_BASE, and IRQARRAY11_IRQ!"]
    NormalOps -->|"PID 3 aliases extra page twice & unmaps 1 VA"| AliasBug["Latent Kernel Hazard (mem.rs:810 vs 1076):<br/>unmap_page calls release_page -> EXTRA_ALLOCATIONS = None<br/>despite remaining active virtual alias"]
```

---

## 4. Eight-Case Failure and Recovery Matrix

| # | Scenario / Fault | Exact Kernel / Service Code Path | Observable Behavior on Dabao Xous | Security & Exclusivity Verdict |
|---|---|---|---|---|
| **1** | **Unprivileged app (`PID >= 4`) attempts `MapMemory` on `0x6039_9000..0x603D_A000` while `PID 3` is running** | `syscall.rs:884` -> `mem.rs::map_range` -> `claim_page` -> `claim_release_move` -> `action_inner` (`mem.rs:942-955`) | Sees `previous_owner == Some(3) != current_pid`; rejects immediately with `Err(Error::MemoryInUse)`. (`allow_alias == true` only permits same-PID aliasing.) | **PROTECTED** (assuming `PID 3` claimed all 65 pages at startup before untrusted code runs). |
| **2** | **Unprivileged app attempts to map `HW_RRC_BASE` or claim `IRQARRAY11_IRQ` while `PID 3` is running** | `mem.rs:937/952` (`MemoryInUse`); `kernel/src/irq.rs:82-84` (`InterruptInUse`) | Both MMIO page (`HW_RRC_BASE`) and IRQ slot (`IRQARRAY11`) reject second claimant. No other `board-dabao` service instantiates `Reram`. | **PROTECTED** while `PID 3` retains ownership of both `HW_RRC_BASE` and `IRQARRAY11_IRQ`. |
| **3** | **Detached app (`IniF`) binary grows into `>= 0x6039_9000`** | `xtask/src/builder.rs:1530-1597`; `xous-app-uf2.rs:188-230`; `loader/src/minielf.rs:355-391`; `bootconfig.rs:170-238` | Build tools perform **no upper-bound size check** below `0x6039_9000`. UF2 flashing overwrites those RRAM pages, and `loader` maps `IniF` XIP pages (`R\|X`) into app PID in `XPT` -> `EXTRA_ALLOCATIONS`, blocking `PID 3` at boot with `MemoryInUse`. | **EXPOSED IN BUILD PIPELINE** — requires explicit linker/build cap enforcing `APP_RRAM_START + image_size <= 0x6039_9000` (`627,456 B` total including `768 B` sigblock). |
| **4** | **Untrusted client crashes `PID 3` via malformed IPC buffer or internal panic** | `services/keystore/.../server.rs:46, 56, 171, 205` (`.unwrap()` on `Buffer::to_original`) -> `arch/riscv/irq.rs:561` -> `ss.terminate_process(3)` -> `mem.rs:1179-1191` & `irq.rs:110-121` | `PID 3` panics and terminates. Kernel deletes `_Keystore server_`, frees `IRQARRAY11_IRQ`, and **resets `EXTRA_ALLOCATIONS` for `[0x6039_9000..0x603D_A000)` and `HW_RRC_BASE` to `None`**. Other running `Fw1` processes can immediately map the RRAM storage pages and `HW_RRC_BASE`. Keystore does not restart. | **VULNERABLE / OWNERSHIP LOST** — client-triggerable crash permanently breaks exclusivity for `APP_RRAM` storage and DoS-locks keystore until reboot. |
| **5** | **`PID 3` voluntarily calls `SysCall::TerminateProcess`** | `syscall.rs:1107-1113` -> `services.rs:2209-2270` -> `process.terminate()` (`L266-283`) | Identical to Case 4: `release_all_memory_for_process(3)` clears `EXTRA_ALLOCATIONS` entries to `None` and `release_interrupts_for_pid(3)` releases `IRQARRAY11_IRQ`. | **VULNERABLE** if `PID 3` ever exits. Service must be non-terminating. |
| **6** | **`PID 3` double-maps a physical RRAM page (`allow_alias = true`) and later unmaps one VA** | `mem.rs:943-950` (same-PID alias succeeds) followed by `mem.rs:805-816` (`unmap_page` -> `release_page` -> `Release` sets `*owner_addr = None`) | Because `EXTRA_ALLOCATIONS` stores `Option<PID>` with no reference count, unmapping the first VA clears ownership to `None` even though the second VA remains mapped in `PID 3` and `mem.rs:1076-1077` assumes unmapping is forbidden. | **LATENT KERNEL BUG** — M3.2.2 keystore must map each reserved page once and never call `UnmapMemory` on it. |
| **7** | **Dynamic `CreateProcess` syscall after `PID 3` termination** | `syscall.rs:1057-1059` -> `services.rs:473-509` (`#[cfg(feature = "bao1x")] if idx + 1 == 3 { continue; }` at `L491-498`) | Kernel permanently skips index 2 (`PID 3`), allocating `PID >= 4` (`Fw1` in `Coreuser`). | **PROTECTED against `ASID 3` hijacking**; `CoreuserId::Fw0` cannot be acquired by a spawned process. (Does **not** stop `PID >= 4` from mapping freed `APP_RRAM` pages per Case 4.) |
| **8** | **Power loss / reset mid-RRAM write or between `RESERVE` and `COMMIT`** | Cold reset -> `boot0`/`boot1` -> `loader` (`XPT` rebuilt cleanly) -> `PID 3` startup claims pages before app launches | All RAM page tables (`EXTRA_ALLOCATIONS`) rebuild from scratch on boot; orphan writes in `[0x6039_9000..0x603D_A000)` remain subject to M3.1.2/M3.1.3 persistent sequence reservation + dual-slot commit verification. | **RECOVERABLE AT PROTOCOL LAYER** assuming power-loss persistence & single-writer ordering; physical RRAM write atomicity **REQUIRES PHYSICAL VALIDATION**. |

---

## 5. Security Assumptions and Unresolved Questions

### A. Verified in `xous-core` (`9d0e861`)
- No stock service in `board-dabao` (`xous-ticktimer`, `xous-log`, `xous-names`, `usb-bao1x`, `bao1x-hal-service`) other than `keystore` (`PID 3`) instantiates `Reram`, claims `IRQARRAY11`, or maps `HW_RRC_BASE` (`xtask/src/main.rs:1023-1025` + codebase search across `services/`).
- `PID 3` (`ASID 3`) cannot be re-allocated after exit/crash (`kernel/src/services.rs:491-498`).
- Kernel debugger memory-patching routine (`kernel/src/arch/riscv/mem.rs:679-682`) explicitly rejects writes above `HW_RERAM_MEM + RRAM_STORAGE_LEN` (`0x603D_A000`), redirecting RRAM array patches (`< 0x603D_A000`, `L687-709`) into shadow RAM pages rather than writing RRAM hardware directly.

### B. Unresolved / Outside `xous-core` / Hardware-Dependent
1. **Boot-time `Coreuser` initialization on physical Dabao A0 (`UNRESOLVED` / `REQUIRES PHYSICAL VALIDATION`):** `loader/src/platform/bao1x/bao1x.rs:296` gates `coreuser_config()` behind `verilator-only`, and `services/keystore/Cargo.toml:144` comments out `"bao1x-hal/security"` for `board-dabao`. Whether external `boot0`/`boot1` (`bao1x-boot`) leaves `Coreuser` enabled, inverted (`CONTROL_INVERT_PRIV`), and locked (`PROTECT = 1`) cleanly across all boots on Dabao A0 cannot be proven from `xous-core` alone and requires inspecting `bao1x-boot` / physical validation.
2. **`RRC` / main-array wafer-probe ACLs on `0x6039_9000..0x603D_A000` (`UNRESOLVED` / `REQUIRES PHYSICAL VALIDATION`):** Per `libs/bao1x-hal/src/coreuser.rs:75-86`, main-array wafer-probe protections primarily write-protect `boot0`; `APP_RRAM` (`0x6030_0000..0x603D_A000`) is assumed writable whenever a process holds both a writable virtual mapping to the target pages and control of `HW_RRC_BASE`. Whether hardware `CoreuserId` affects RRAM main-array writes inside `APP_RRAM` requires hardware validation.
3. **Kernel supervisor/patch behavior with `release_all_memory_for_process` (`CONDITIONALLY RESOLVED — DESIGN CHOICE FOR M3.2.2`):** Stock `kernel/src/mem.rs:1177-1192` clears `EXTRA_ALLOCATIONS` on `PID 3` termination. Eliminating this risk completely requires either zero panics in `PID 3` (software hardening) or a tiny kernel invariant hardening patch (e.g., retaining ownership / halting on `PID 3` fatal trap under `bao1x`).

---

## 6. Narrowest Safe M3.2.2 Architecture

To close every verified ownership and lifecycle gap without expanding the TCB or rewriting Xous memory management, M3.2.2 should implement the following minimal architecture:

1. **Pre-untrusted-execution exclusive claim in `PID 3` (`keystore` startup):**
   - Map `0x6039_9000..0x603D_A000` (all 65 contiguous pages = `0x4_1000` bytes), `HW_RRC_BASE`, and claim `IRQARRAY11` **once at `keystore` boot**, immediately inside initialization *before* calling `xous_names::register_name("_Keystore server_", None)` or servicing any external IPC.
   - Use **exactly one** virtual mapping per physical page (no double-mapping / aliasing) and **never call `UnmapMemory`** on any owned RRAM or RRC page.
   - If claiming `[0x6039_9000..0x603D_A000)` returns `Error::MemoryInUse`, treat it as a fatal boot integrity fault (detached app overlap or conflicting mapper) and fail-closed rather than silently continuing without storage protection.

2. **Eliminate client-triggerable panics in `PID 3` (`keystore` hardening):**
   - In all new PALIMPSEST IPC handlers **and** audit-adjacent upstream handlers in `services/keystore/src/platform/baosec/server.rs`, replace `.unwrap()` on `Buffer::to_original` (`L46, 56, 171, 205`) and invalid-argument `panic!` calls with checked error returns (`xous::return_scalar` / error codes) so no malformed client `rkyv` payload or oversized checkpoint buffer can crash `PID 3`.
   - Maintain fixed, pre-allocated staging buffers in `PID 3` sized to `<= 4,096 B` chunk limits to prevent heap/OOM panics under untrusted request floods.

3. **Build-time and UF2-pack-time detached-app boundary enforcement:**
   - Enforce a hard upper bound in the PALIMPSEST detached-app build/linker script and UF2 packaging check:
     `APP_RRAM_START + detached_image.len() <= 0x6039_9000` (`detached_image.len() <= 0x9_9300` = `627,456` bytes including the `768`-byte `sigblock`, leaving `0x9_9000` = `626,688` bytes for `IniF` payload from `0x6030_0000`).
   - Note also upstream `xtask/src/builder.rs:1597` (`app-presign.img` return bug) and ensure detached `apps.uf2` packets never emit blocks covering `>= 0x6039_9000`.

4. **Optional defense-in-depth kernel patch (recommended before hardware deployment):**
   - In `kernel/src/services.rs` / `kernel/src/arch/riscv/irq.rs` / `kernel/src/mem.rs`, consider halting or rebooting on fatal `PID 3` termination under `bao1x` (or skipping `EXTRA_ALLOCATIONS` release when `pid.get() == 3`), closing even the theoretical post-crash `App -> RRAM` claim window.

5. **Preserve strict privilege separation for M3.2.2 IPC:**
   - Untrusted PALIMPSEST app (`PID >= 4`, `Fw1`) never maps `0x6039_9000..0x603D_A000`, `HW_RRC_BASE`, or `COLLATERAL_SECRET`.
   - All `HKDF-SHA256`, `AES-256-GCM-SIV`, `RESERVE` / `COMMIT` / `RECOVER` transitions (`M3.1.2` / `M3.1.3`), and `Reram` writes execute exclusively inside `PID 3`.
