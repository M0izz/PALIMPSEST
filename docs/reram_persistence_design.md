# PALIMPSEST — Phase V: Crash-Consistent ReRAM Persistence & Recovery

## 1. Target Hardware Constraints (`dabao-sdk/src/bao1x/hardware_rram/include/hardware/rram.h`, `dabao-sdk/src/bao1x/hardware_rram/rram.c`)

- **Writable Runtime Storage Window**: `RRAM_USER_BASE = 0x60160000` through `RRAM_USER_TOP = 0x603DA000` (`2,596,864 B` ≈ `2.48 MiB`). Never touch `< 0x60060000` (`boot0`/`boot1`) or `>= 0x603DA000` (one-way counters/keys).
- **Physical Page Granularity**: **`32 B`** (`RRAM_PAGE_SIZE`, `4 x 64-bit` words). Unaligned writes force internal read-modify-write, increasing write amplification and power-tear risk.
- **Interrupt & Cache Rules**: `write_page_raw` masks `mstatus.MIE` (since RRC commits to the last touched ReRAM address) and executes `fence.i` + `.word 0x500F` VexRiscv data cache flush before readback verify. `RRC_CR` is write-only (`0xFC00`/`0xFC02`).

---

## 2. Dual-Slot Atomic Streaming Format ([pal_checkpoint.h](../c_runtime/include/palimpsest/pal_checkpoint.h), [pal_checkpoint.c](../c_runtime/src/pal_checkpoint.c))

- **Slot Sizing**: Two `128 KiB` slots (`PAL_CKPT_MIN_SLOT_BYTES = 131,072 B`, total `256 KiB` = `10.1%` of `RRAM_USER_SIZE`).
- **Zero Large RAM Copy**: `pal_checkpoint_save` streams directly from `const pal_sim_t *sim` through a `32 B` page buffer (`ckpt_page_writer_t`), eliminating a duplicate `~115 KiB` SRAM staging buffer.
- **Slot Layout (`32 B` aligned)**:
  1. `+0 .. +31` **Header Page**: `magic ("PALC")`, `version (1)`, `commit_seq (u64)`, `payload_len (u32)`, `payload_crc32 (u32)`, `tick (u32)`, `header_crc32 (u32)`.
  2. `+32 .. +32+ceil32(len)-1` **Compact Streamed Payload**: `pal_ckpt_fixed_body_t` (`config`, `rng`, `memory_accountant`, `env_config`, `cohorts[64]`, cumulative telemetry) + active `env.cells[width*height]` + active `living_count` `(org_slot, genome_slot, organism, genome)` entries + recorded `lineage.nodes[lineage.count]`. *(Typical mid-run payload `~25–55 KiB`, worst case `~114 KiB` vs `136,576 B` sparse `pal_sim_t`.)*
  3. `+(slot_stride - 32) .. end` **Commit Footer Page**: `footer_magic ("COMT")`, `state = 1`, `commit_seq`, `payload_len`, `payload_crc32`, `header_crc32`, `footer_crc32`.

### Four-Stage Atomic Write Sequence (Ping-Pong Alternation)

1. **Stage 1**: Overwrite target (older/inactive) slot's Commit Footer page with `0xFF` bytes (previous slot remains valid and untouched).
2. **Stage 2**: Write `32 B` Header Page.
3. **Stage 3**: Stream payload sequentially in `32 B` aligned pages (no read-modify-write).
4. **Stage 4**: Write the atomic `32 B` Commit Footer Page **last** — making the new `commit_seq` authoritative only after every payload byte and checksum matches.

---

## 3. Recovery & Fault-Injection Validation

- `pal_checkpoint_recover` probes both slots, validates Header CRC32, Footer CRC32, cross-checks Header vs Footer (`commit_seq`, `payload_len`, `payload_crc32`, `header_crc32`), validates structural payload bounds, and streams full IEEE CRC32 over payload **before** touching `out_sim`, selecting the valid slot with the highest `commit_seq`.
- **RV32 Fault-Injection Tests ([test_platform.c](../c_runtime/tests/test_platform.c))**: Simulates `16 B` partial-page IO tears on Stage 1 (footer invalidate), Stage 2 (header write), Stage 3 (mid-payload write), and Stage 4 (commit footer tear), plus single-bit payload corruption. In every case, the torn slot is rejected, the previous valid checkpoint is recovered cleanly, and continuing simulation matches the uninterrupted `PAL_PRNG_PCG32_V1` trajectory bit-for-bit.
- **Physical Limitations**: Wear leveling and physical power-loss electrical characterization on bare-silicon ReRAM remain **unverified** under the current authorization boundary.
