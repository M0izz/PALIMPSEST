# PALIMPSEST — Phase X: Reproducible Emulator Demonstration & Walkthrough

> **Hardware Disclosure**: All RISC-V checks in this walkthrough run inside **`BaochipRig`** (Unicorn RV32 functional emulator). Physical execution on Dabao rev A0 (`COM6`, `DEVELOPER_MODE == 0`) is currently **BLOCKED BY AUTHORIZATION** and was never attempted.

## 1. Quick Reproduction Command

```powershell
# Python reference + BaochipRig RV32 checkpoint/fault-injection/observer demo
python experiments\run_demo.py
```

## 2. 2–3 Minute Demo Walkthrough Script

1. **[0:00–0:25] Thesis & Safety Framing**: Introduce PALIMPSEST (*"An artificial ecology shaped by the silicon it inhabits"*). Show that organisms are bounded 10-opcode programs (`SENSE`, `MOVE`, `GATHER`, `METABOLIZE`, `REPRODUCE`, `MUTATE`, `SKIP_IF`, `WAIT`, `HALT`, `NOOP`) running inside deterministic spatial competition, and explicitly note the factory-locked Dabao security boundary.
2. **[0:25–1:05] Substrate Constraint Contrast (`A` vs `D`)**: Walk through the demo stdout for `seed=20261215` under `PAL_PRNG_PCG32_V1` comparing Condition `A` (Reference: `final_pop=62`, `births=181`, `shannon=3.2537` bits, `vcost=101,232`) against Condition `D` (8 KiB Memory + 18-unit Execution Cap: `final_pop=44`, `births=125`, `shannon=3.4994` bits, `vcost=80,225`). Emphasize bit-exact cross-language parity with C99 on RV32.
3. **[1:05–1:45] Crash-Consistent 32B ReRAM Persistence**: Explain the `run_platform_emu.py` output: a simulation runs 10 ticks, commits a `32 B`-page streamed checkpoint (`Slot 0`), simulates interrupted `16 B` partial-page writes at all 4 stages (`footer invalidate`, `header`, `mid-payload`, `commit footer`) on `Slot 1`, recovers `Slot 0` cleanly, and resumes ticks `10..19` with bit-exact PCG32 state parity against an uninterrupted 20-tick run.
4. **[1:45–2:20] Hardware Readiness & Observer Protocol**: Show the transport-independent `PL` CRC32 observer telemetry frame generation, TRNG mode gating (deterministic vs fail-closed hardware-seeded vs flagged fallback), and the static `8 KiB` stack budget analysis (`5,472 B` max production chain in [hardware_capability_matrix.md](hardware_capability_matrix.md)).
5. **[2:20–2:40] Limitations & Next Steps**: Summarize the emulator vs physical silicon boundary (no modeled physical TRNG/USB/BIO latency) and readiness for maintainer-authorized Dabao deployment.
