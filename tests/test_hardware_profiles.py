"""Tests for hardware abstraction profiles and strict provenance enforcement."""

from dataclasses import fields

import pytest

from palimpsest.hardware.profiles import (
    DABAO_A0_MODEL,
    SOFTWARE_REFERENCE,
    HardwareProfile,
    Provenance,
    TrackedParameter,
    validate_hardware_profile,
)


def test_profiles_validate_cleanly() -> None:
    validate_hardware_profile(SOFTWARE_REFERENCE)
    validate_hardware_profile(DABAO_A0_MODEL)


def test_dabao_unknown_parameters_remain_none() -> None:
    unknown_fields = [
        "measured_organism_tick_cycles",
        "measured_trng_words_per_sec",
        "measured_rram_page_write_us",
        "measured_bio_speedup_factor",
        "measured_power_mw",
        "rram_endurance_cycles_verified",
    ]
    for fname in unknown_fields:
        param = getattr(DABAO_A0_MODEL, fname)
        assert isinstance(param, TrackedParameter)
        assert param.provenance == Provenance.UNKNOWN
        assert param.value is None


def test_dabao_documented_constraints_match_sdk_and_audit() -> None:
    assert DABAO_A0_MODEL.silicon_stepping.value == "A0"
    assert DABAO_A0_MODEL.silicon_stepping.provenance == Provenance.DOCUMENTED
    assert DABAO_A0_MODEL.sram_bytes.value == 2_097_152
    assert DABAO_A0_MODEL.rram_page_bytes.value == 32
    assert DABAO_A0_MODEL.has_dynamic_heap.value is False
    assert DABAO_A0_MODEL.bio_cores.value == 4
    assert DABAO_A0_MODEL.trng_max_words_per_call.value == 256


def test_tracked_parameter_rejects_invented_unknown_or_empty_known() -> None:
    with pytest.raises(ValueError):
        TrackedParameter(123, Provenance.UNKNOWN, "Should not invent a value")
    with pytest.raises(ValueError):
        TrackedParameter(None, Provenance.DOCUMENTED, "Missing value")
    with pytest.raises(ValueError):
        TrackedParameter(42, Provenance.ASSUMED, "")


def test_all_hardware_profile_parameters_have_valid_provenance() -> None:
    for profile in (SOFTWARE_REFERENCE, DABAO_A0_MODEL):
        for f in fields(HardwareProfile):
            if f.name in ("name", "description"):
                continue
            tp = getattr(profile, f.name)
            assert isinstance(tp, TrackedParameter)
            assert tp.provenance in set(Provenance)
