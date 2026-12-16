# PALIMPSEST — Phase VIII: Autonomous Runtime & Observer Architecture

## 1. System Principle: Non-Authoritative Observer

- **Device Authority**: The embedded RV32 runtime owns simulation stepping (`pal_sim_step`), spatial grid, energy/metabolic conservation, lineage archive, and crash-safe ReRAM checkpoints (`pal_checkpoint_save` / `pal_checkpoint_recover`).
- **Observer Role**: The laptop companion app is strictly an inspection terminal and supervisory operator console. Even if the USB/UART link drops or the laptop sleeps/disconnects, the device simulation continues running autonomously and periodically commits crash-consistent `32 B`-aligned dual-slot ReRAM checkpoints.
- **Watchdog Safety**: Autonomous device loops feed the SP805 hardware watchdog (`pal_hal_wdt_feed`, `<= 98s` period) at every tick boundary and around multi-page ReRAM commits.

---

## 2. Transport-Independent Observer Wire Protocol ([pal_observer.h](../c_runtime/include/palimpsest/pal_observer.h), [pal_observer.c](../c_runtime/src/pal_observer.c))

All messages use a uniform self-synchronizing binary frame over any byte stream (TinyUSB CDC, `UDMA UART2` DMA TX, or test host buffer):

| Byte Offset | Size | Field | Description |
| --- | ---: | --- | --- |
| `0..1` | `2` | `SYNC` | Fixed `0x50, 0x4C` (`"PL"`) |
| `2` | `1` | `VERSION` | Protocol version `1` |
| `3` | `1` | `MSG_TYPE` | `0x01 STATUS_SNAPSHOT`, `0x02 TICK_SUMMARY`, `0x03 CHECKPOINT_EVENT`, `0x10 CMD_SET_RUNSTATE` |
| `4..5` | `2` | `SEQ` | Little-endian monotonic sequence number |
| `6..7` | `2` | `PAY_LEN` | Little-endian payload byte count (`<= 128`) |
| `8..8+L-1` | `L` | `PAYLOAD` | Packed little-endian integers/hashes (`0x02` emits `tick`, `pop`, `births`, `deaths`, `unique_genomes`, `max_lineage_depth`, `mem_used`, `peak_mem_tick`, `throttles`, `total_env_resources_lo32`, `rng.state`) |
| `end-4..end-1` | `4` | `CRC32` | IEEE 802.3 CRC32 over `[0 .. 8+L-1]` |

---

## 3. Companion Application Views (Observer UI Plan)

1. **Living World**: `10x10` spatial resource heatmap and per-cell organism occupancy badges rendered from periodic status/grid snapshots.
2. **Evolution Tree**: DAG/tree visualization built lazily from lineage records (`organism_id`, `parent_id`, `founder_id`, `generation`, `birth_tick`, `death_tick`).
3. **Genetic Laboratory**: Inspector showing evolved `64`-instruction genomes, mutation histories, unique genome counts, and Shannon diversity curve (`<= 120`+ ticks).
4. **Memory Archive**: Real-time plot of live SRAM state bytes vs transient intra-tick peaks (`512 + 64N + 4L + 24D`) and execution-budget throttle breakdowns by opcode.
5. **Resurrection / Recovery**: Dual-slot ReRAM probe status (`Slot 0` / `Slot 1` commit sequence numbers, CRC status, last recovered tick, and interrupted-commit detection alerts).

---

## 4. Verification Status

- Frame encoder, decoder, CRC32 integrity rejection (`PAL_ERR_CORRUPT`), `PAL_OBS_MSG_TICK_SUMMARY` (`48 B` payload / `60 B` wire frame), and `PAL_OBS_MSG_CMD_SET_RUNSTATE` command round-trip are **compiled and verified on RV32 in `BaochipRig`** (`test_platform.elf`).
- Live physical Dabao board streaming (`COM6` / TinyUSB CDC) remains **BLOCKED BY AUTHORIZATION**.
