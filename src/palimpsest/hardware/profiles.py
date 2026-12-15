"""Hardware abstraction profiles with explicit provenance tracking.

Every parameter in a HardwareProfile is wrapped in TrackedParameter and tagged
with one of:
  - DOCUMENTED:   Directly stated in SDK headers, linker scripts, or read-only boot1 audit.
  - MEASURED:     Empirically measured on target hardware or host runtime.
  - ASSUMED:      Provisional modeling choice awaiting empirical verification.
  - EXPERIMENTAL: Controlled experimental hypothesis parameter (not hardware-derived).
  - UNKNOWN:      Not yet known; value MUST remain None rather than being invented.
"""

from __future__ import annotations

from dataclasses import dataclass, fields
from enum import Enum
from typing import Any


class Provenance(str, Enum):
    DOCUMENTED = "DOCUMENTED"
    MEASURED = "MEASURED"
    ASSUMED = "ASSUMED"
    EXPERIMENTAL = "EXPERIMENTAL"
    UNKNOWN = "UNKNOWN"


@dataclass(frozen=True)
class TrackedParameter:
    """Single hardware or substrate parameter paired with explicit provenance."""

    value: Any
    provenance: Provenance
    source: str
    notes: str = ""

    def __post_init__(self) -> None:
        if not isinstance(self.provenance, Provenance):
            raise TypeError(f"Invalid provenance: {self.provenance!r}")
        if self.provenance == Provenance.UNKNOWN and self.value is not None:
            raise ValueError(
                f"UNKNOWN parameter must have value=None, got {self.value!r}"
            )
        if self.provenance != Provenance.UNKNOWN and self.value is None:
            raise ValueError(
                f"Parameter with provenance {self.provenance.value} cannot have value=None"
            )
        if not self.source:
            raise ValueError("TrackedParameter requires a non-empty source description")


@dataclass(frozen=True)
class HardwareProfile:
    """Substrate constraint model used to parameterize or contextualize simulations."""

    name: str
    description: str

    # Substrate identity & clocks
    silicon_stepping: TrackedParameter
    cpu_clock_hz: TrackedParameter
    bio_clock_hz: TrackedParameter
    perclk_hz: TrackedParameter

    # Memory limits
    sram_bytes: TrackedParameter
    ifram0_usable_bytes: TrackedParameter
    ifram1_bytes: TrackedParameter
    program_rram_max_bytes: TrackedParameter
    user_rram_bytes: TrackedParameter
    rram_page_bytes: TrackedParameter
    main_stack_bytes: TrackedParameter
    trap_stack_bytes: TrackedParameter
    has_dynamic_heap: TrackedParameter

    # Coprocessor & entropy hardware
    trng_max_words_per_call: TrackedParameter
    bio_cores: TrackedParameter
    bio_imem_bytes_per_core: TrackedParameter

    # Provisional ecology sizing bounds
    max_organisms_budget: TrackedParameter
    max_genome_instructions: TrackedParameter
    max_instructions_per_tick: TrackedParameter

    # Unmeasured target performance & physical metrics (must stay UNKNOWN on Dabao until measured)
    measured_organism_tick_cycles: TrackedParameter
    measured_trng_words_per_sec: TrackedParameter
    measured_rram_page_write_us: TrackedParameter
    measured_bio_speedup_factor: TrackedParameter
    measured_power_mw: TrackedParameter
    rram_endurance_cycles_verified: TrackedParameter


def validate_hardware_profile(profile: HardwareProfile) -> None:
    """Validate that every TrackedParameter on a profile respects provenance rules."""
    if not profile.name:
        raise ValueError("HardwareProfile.name must be non-empty")
    for f in fields(HardwareProfile):
        if f.name in ("name", "description"):
            continue
        val = getattr(profile, f.name)
        if not isinstance(val, TrackedParameter):
            raise TypeError(f"{f.name} must be TrackedParameter, got {type(val).__name__}")
        if val.provenance == Provenance.UNKNOWN and val.value is not None:
            raise ValueError(f"{profile.name}.{f.name} is UNKNOWN so value must be None")


SOFTWARE_REFERENCE = HardwareProfile(
    name="SOFTWARE_REFERENCE",
    description="Laptop Python reference simulation baseline (deterministic software PRNG, host memory).",
    silicon_stepping=TrackedParameter(
        "host-x86_64-python",
        Provenance.ASSUMED,
        "Host simulation abstraction",
        "Not silicon; software reference baseline.",
    ),
    cpu_clock_hz=TrackedParameter(
        1,
        Provenance.ASSUMED,
        "Abstract virtual tick unit",
        "Software runs at host OS speed; virtual cost is measured separately from wall-clock time.",
    ),
    bio_clock_hz=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Software reference has no BIO coprocessor",
    ),
    perclk_hz=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Software reference has no hardware UDMA peripheral clock",
    ),
    sram_bytes=TrackedParameter(
        64 * 1024 * 1024,
        Provenance.ASSUMED,
        "Logical software reference memory cap",
        "Abundant compared to embedded SRAM.",
    ),
    ifram0_usable_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No IFRAM DMA bank in software reference",
    ),
    ifram1_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No IFRAM1 bank in software reference",
    ),
    program_rram_max_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No on-chip ReRAM code partition in software reference",
    ),
    user_rram_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No on-chip ReRAM storage partition in software reference",
    ),
    rram_page_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Not applicable in software reference",
    ),
    main_stack_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Managed by Python runtime",
    ),
    trap_stack_bytes=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Not applicable in software reference",
    ),
    has_dynamic_heap=TrackedParameter(
        True,
        Provenance.DOCUMENTED,
        "Python 3 runtime provides dynamic heap allocation",
    ),
    trng_max_words_per_call=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "Uses deterministic seeded Python random.Random instead of hardware TRNG",
    ),
    bio_cores=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No BIO coprocessor in software reference",
    ),
    bio_imem_bytes_per_core=TrackedParameter(
        0,
        Provenance.ASSUMED,
        "No BIO IMEM in software reference",
    ),
    max_organisms_budget=TrackedParameter(
        256,
        Provenance.ASSUMED,
        "Software reference default population capacity",
    ),
    max_genome_instructions=TrackedParameter(
        64,
        Provenance.ASSUMED,
        "Bounded genome length matching future C struct array sizing",
    ),
    max_instructions_per_tick=TrackedParameter(
        16,
        Provenance.ASSUMED,
        "Bounded per-organism execution budget per simulation tick",
    ),
    measured_organism_tick_cycles=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not applicable / not a RISC-V cycle measurement",
    ),
    measured_trng_words_per_sec=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not applicable in software reference",
    ),
    measured_rram_page_write_us=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not applicable in software reference",
    ),
    measured_bio_speedup_factor=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not applicable in software reference",
    ),
    measured_power_mw=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not measured on host laptop",
    ),
    rram_endurance_cycles_verified=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not applicable in software reference",
    ),
)


DABAO_A0_MODEL = HardwareProfile(
    name="DABAO_A0_MODEL",
    description=(
        "Provisional Baochip-1x A0 Dabao architectural constraint profile. "
        "Values are strictly separated into DOCUMENTED (SDK/audit), ASSUMED (provisional sizing), "
        "and UNKNOWN (unmeasured hardware metrics kept as None)."
    ),
    silicon_stepping=TrackedParameter(
        "A0",
        Provenance.DOCUMENTED,
        "Read-only boot1 audit output on COM6 (Stepping is: A0)",
    ),
    cpu_clock_hz=TrackedParameter(
        350_000_000,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_regs/include/hardware/regs/addressmap.h (ACLK_HZ)",
    ),
    bio_clock_hz=TrackedParameter(
        700_000_000,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_regs/include/hardware/regs/addressmap.h (FCLK_HZ)",
        "boot1 hands over at 350 MHz; bio_init(700000000) selects fast mode.",
    ),
    perclk_hz=TrackedParameter(
        99_000_000,
        Provenance.DOCUMENTED,
        "dabao-sdk/README.md & uart.c (integer PLL divider from 48 MHz crystal)",
    ),
    sram_bytes=TrackedParameter(
        2_097_152,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (SRAM LENGTH = 0x200000 at 0x61000000)",
    ),
    ifram0_usable_bytes=TrackedParameter(
        126_976,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (IFRAM0 LENGTH = 0x1F000; top 4 KB reserved for boot console)",
    ),
    ifram1_bytes=TrackedParameter(
        131_072,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (IFRAM1 LENGTH = 0x20000 at 0x50020000)",
    ),
    program_rram_max_bytes=TrackedParameter(
        1_047_296,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (0x60060300 to 0x60160000 = 0xFFD00 bytes)",
    ),
    user_rram_bytes=TrackedParameter(
        2_596_864,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_rram/include/hardware/rram.h (0x60160000 to 0x603DA000)",
    ),
    rram_page_bytes=TrackedParameter(
        32,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_rram/include/hardware/rram.h (RRAM_PAGE_SIZE)",
    ),
    main_stack_bytes=TrackedParameter(
        8_192,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (_stack_size = 0x2000)",
    ),
    trap_stack_bytes=TrackedParameter(
        2_048,
        Provenance.DOCUMENTED,
        "dabao-sdk/bao1x.ld (_trap_stack_size = 0x800)",
    ),
    has_dynamic_heap=TrackedParameter(
        False,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/common/bao_stdlib/stdlib.c & sevs_runtime.h (no malloc/heap)",
    ),
    trng_max_words_per_call=TrackedParameter(
        256,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_trng/trng.c (TRNG_MAX_WORDS = 256)",
    ),
    bio_cores=TrackedParameter(
        4,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_bio/include/hardware/bio.h (BIO_CFGINFO_CORES = 4)",
    ),
    bio_imem_bytes_per_core=TrackedParameter(
        4_096,
        Provenance.DOCUMENTED,
        "dabao-sdk/src/bao1x/hardware_bio/include/hardware/bio.h (BIO_IMEM_SIZE = 0x1000)",
    ),
    max_organisms_budget=TrackedParameter(
        256,
        Provenance.ASSUMED,
        "Provisional static array sizing target for future bare-metal C port",
    ),
    max_genome_instructions=TrackedParameter(
        64,
        Provenance.ASSUMED,
        "Provisional fixed genome array capacity per organism for static SRAM budgeting",
    ),
    max_instructions_per_tick=TrackedParameter(
        16,
        Provenance.ASSUMED,
        "Provisional per-organism timestep execution cap",
    ),
    measured_organism_tick_cycles=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not yet measured on physical Baochip-1x hardware",
    ),
    measured_trng_words_per_sec=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not yet measured on physical Baochip-1x hardware",
    ),
    measured_rram_page_write_us=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not yet measured on physical Baochip-1x hardware; do not implement ReRAM writes yet",
    ),
    measured_bio_speedup_factor=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not yet measured on physical Baochip-1x hardware",
    ),
    measured_power_mw=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not yet measured on physical Dabao hardware",
    ),
    rram_endurance_cycles_verified=TrackedParameter(
        None,
        Provenance.UNKNOWN,
        "Not verified in SDK or measured on this A0 unit",
    ),
)

validate_hardware_profile(SOFTWARE_REFERENCE)
validate_hardware_profile(DABAO_A0_MODEL)
