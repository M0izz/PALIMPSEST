# Hardware Abstraction & Provenance Policy

PALIMPSEST strictly forbids fabricating target silicon metrics before they are observed on hardware. Every field of `HardwareProfile` is wrapped in `TrackedParameter(value, provenance, source, notes)` using exactly four provenance categories:

- `DOCUMENTED`: Verified directly in `dabao-sdk` linker scripts/headers or read-only `boot1` `audit` output (`COM6`).
- `MEASURED`: Observed empirically on target hardware or host runtime.
- `ASSUMED`: Provisional modeling parameter chosen for Milestone 1.1 simulation sizing.
- `UNKNOWN`: Not yet measured; `TrackedParameter` enforces `value is None`.

## `DABAO_A0_MODEL` Documented Constraints

Verified from `dabao-sdk` and read-only `COM6` `audit`:

- **Silicon Stepping**: `A0`
- **Clocks**: `ACLK = 350 MHz`, `FCLK (BIO) = 700 MHz`, `perclk = 99 MHz`
- **Memory**: `2 MB` SRAM (`0x61000000`), `124 KB` usable `IFRAM0`, `128 KB` `IFRAM1`, no dynamic heap (`malloc` absent)
- **Stacks**: `8 KB` main stack, `2 KB` trap stack (`bao1x.ld`)
- **ReRAM**: `1,047,296` bytes max program space (`0x60060300`–`0x60160000`), `2,596,864` bytes runtime user space (`0x60160000`–`0x603DA000`), `32`-byte page writes
- **Peripherals**: `4` BIO PicoRV32 cores (`4096 B` IMEM each), TRNG max `256` 32-bit words per call

## Explicitly Unknown Until Hardware Qualification

- `measured_organism_tick_cycles` (`UNKNOWN`)
- `measured_trng_words_per_sec` (`UNKNOWN`)
- `measured_rram_page_write_us` (`UNKNOWN`)
- `measured_bio_speedup_factor` (`UNKNOWN`)
- `measured_power_mw` (`UNKNOWN`)
- `rram_endurance_cycles_verified` (`UNKNOWN`)
