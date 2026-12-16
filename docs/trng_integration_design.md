# PALIMPSEST — Phase VI: Hardware TRNG Integration Design

## 1. Audited Baochip-1x TRNG Hardware Interface (`dabao-sdk/src/bao1x/hardware_trng/include/hardware/trng.h`, `dabao-sdk/src/bao1x/hardware_trng/trng.c`)

- **Peripheral**: `SCE_TRNG_BASE` (`0x4002E000`) inside the Secure Crypto Engine, buffered through `FIFO5` / `RNG_BUF_B`.
- **API Behavior**:
  - `trng_init()` enables `FIFO5`.
  - `trng_generate(uint32_t *buf, uint32_t word_count)` clears `FIFO5`, configures all ring-oscillator sources (`TRNG_CRSRC=0xFFFF`, `TRNG_CRANA=0xFFFF`), triggers generation (`TRNG_AR=0x5A`), polls `FIFO5_COUNT()` against `TRNG_TIMEOUT_MS = 1000` (`millis()`), reads up to `TRNG_MAX_WORDS = 256` words, and resets the engine (`0` success, `-1` invalid count, `-2` timeout).
  - `trng_random()` discards `trng_generate` error status (`return val` even on timeout) — **forbidden** in PALIMPSEST HAL adapters.
- **Emulator Gap**: `BaochipRig` (`sce_model.py`) does not provide ring-oscillator TRNG simulation (`FIFO5`/`RNG_BUF_B`), so silicon entropy quality and startup latency cannot be verified inside the emulator.

---

## 2. Reproducibility-Preserving Architecture ([pal_entropy.h](../c_runtime/include/palimpsest/pal_entropy.h), [pal_entropy.c](../c_runtime/src/pal_entropy.c))

1. **`PAL_ENTROPY_MODE_DETERMINISTIC`**: Ignores HAL entropy entirely and seeds `PAL_PRNG_PCG32_V1` directly from the caller's explicit `64`-bit research seed (`pal_prng_seed`). Reproduces Python/C experiments bit-for-bit.
2. **`PAL_ENTROPY_MODE_HARDWARE_SEEDED`**: Calls `pal_hal_get_entropy(hal, raw_words, 2)` and records the exact two `32`-bit root words in `pal_entropy_seed_report_t` before initializing `PAL_PRNG_PCG32_V1` so an entire autonomous hardware run can later be replayed deterministically once its `64`-bit `resolved_seed` is logged. Fails closed on missing HAL (`PAL_ERR_UNSUPPORTED`), timeout (`PAL_ERR_TIMEOUT`), or degenerate/stuck words (`0,0`, `all-1s`, or `w0 == w1` → `PAL_ERR_IO`).
3. **`PAL_ENTROPY_MODE_AUTHORIZED_FALLBACK`**: Attempts hardware acquisition first; only if explicitly authorized by the operator does it fall back to a documented seed while recording `used_authorized_fallback = 1` and preserving `hw_status`.

> [!NOTE]
> Reseeding PCG32 mid-simulation from hardware TRNG is intentionally excluded from standard runs because unlogged mid-run reseeds break deterministic cross-language replay and observer auditability. Any future autonomous hardware-seeded mode should log the exact `64`-bit seed into ReRAM checkpoints (`pal_sim_t.rng` captures it automatically once seeded).
