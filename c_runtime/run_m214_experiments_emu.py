"""Execute M2.1.4 30-seed x 5-condition (150 runs) RV32 + Python parity & paired stats.

Outputs (preserving historical M1.2 reports):
- experiments/reports/m214_results.json
- experiments/reports/m214_report.md
"""

from __future__ import annotations

import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
import json
import math
from pathlib import Path
import random
from statistics import mean, median, stdev
import struct
import sys
import time
from typing import Any

C_ROOT = Path(__file__).resolve().parent
PAL_ROOT = C_ROOT.parent
EMU_DIR = PAL_ROOT.parent / "dabao-sdk" / "tools" / "emu"
SRC_DIR = PAL_ROOT / "src"

sys.path.insert(0, str(EMU_DIR))
sys.path.insert(0, str(SRC_DIR))
sys.path.insert(0, str(PAL_ROOT))

from baochip_emu import BaochipRig  # noqa: E402
from palimpsest import INSTRUCTION_SPECS, PRNG_PCG32_V1, Opcode, Simulation  # noqa: E402
from experiments.run_m12_experiments import (  # noqa: E402
    SEEDS,
    build_conditions,
    build_provenance_manifest,
    build_sim_config,
    dist_stats,
    exploratory_mutator_genome,
)
from palimpsest import default_forager_genome  # noqa: E402

REP_HEAD_FMT = "<2IQ"
REP_HEAD_SIZE = struct.calcsize(REP_HEAD_FMT)  # 16 B
COND_FMT = "<5Qq9d28I7I10I10I10I65H2x"
COND_SIZE = struct.calcsize(COND_FMT)  # 512 B
assert COND_SIZE == 512, COND_SIZE

OP_NAMES = tuple(INSTRUCTION_SPECS[Opcode(i)].name for i in range(10))
FAIL_REASONS = (
    "dead",
    "already_reproduced",
    "low_energy",
    "low_age",
    "max_population",
    "cell_full",
    "memory_budget",
)

# Two-sided t_{0.975, df} exact values for small/medium sample counts (df=29 -> 2.04523)
T_CRIT_975 = {
    1: 12.706204736432095,
    2: 4.302652729911275,
    4: 2.7764451051977987,
    9: 2.2621571627409915,
    19: 2.093024054408263,
    29: 2.045229642132703,
}


def _decode_cond_out(raw: bytes) -> dict[str, Any]:
    u = struct.unpack(COND_FMT, raw)
    (
        rng_s,
        rng_i,
        cvc,
        r_cons,
        r_repl,
        e_sum,
        shannon,
        mean_e,
        med_e,
        mean_gl,
        div_ratio,
        pmem_util,
        e_util,
        mvc_tick,
        mvc_life,
    ) = u[0:15]
    (
        status,
        ticks_ex,
        has_ext,
        ext_tick,
        fpop,
        ppop,
        births,
        deaths,
        muts,
        ratts,
        mgen,
        mdepth,
        lcnt,
        uniq_g,
        gl_min,
        gl_max,
        has_mb,
        mb_bytes,
        pmem,
        fmem,
        mfail,
        has_eb,
        eb_tick,
        throt,
        att,
        exe,
        blk,
        rej,
    ) = u[15:43]
    rfail_arr = u[43:50]
    throt_arr = u[50:60]
    rej_arr = u[60:70]
    insn_arr = u[70:80]
    gdist_arr = u[80:145]

    return {
        "status": status,
        "rng_state": rng_s,
        "rng_inc": rng_i,
        "ticks_executed": ticks_ex,
        "extinct_at_tick": ext_tick if has_ext else None,
        "survived": (has_ext == 0 and fpop > 0),
        "final_population": fpop,
        "peak_population": ppop,
        "total_births": births,
        "total_deaths": deaths,
        "total_mutations": muts,
        "total_reproduction_attempts": ratts,
        "reproduction_success_rate": (births / ratts) if ratts > 0 else 0.0,
        "reproduction_failures_by_reason": {
            r: rfail_arr[i] for i, r in enumerate(FAIL_REASONS) if rfail_arr[i] > 0
        },
        "final_energy_sum": e_sum,
        "final_mean_energy": mean_e,
        "final_median_energy": med_e,
        "final_genome_length_min": gl_min,
        "final_genome_length_max": gl_max,
        "final_mean_genome_length": mean_gl,
        "final_genome_length_distribution": {
            str(i): gdist_arr[i] for i in range(65) if gdist_arr[i] > 0
        },
        "final_unique_genomes": uniq_g,
        "final_genetic_diversity_ratio": div_ratio,
        "final_shannon_diversity": shannon,
        "max_generation_reached": mgen,
        "max_lineage_depth": mdepth,
        "lineage_count": lcnt,
        "memory_budget_bytes": mb_bytes if has_mb else None,
        "peak_memory_used_bytes": pmem,
        "final_memory_used_bytes": fmem,
        "peak_memory_utilization": pmem_util if has_mb else None,
        "total_memory_allocation_failures": mfail,
        "execution_budget_per_tick": eb_tick if has_eb else None,
        "mean_execution_budget_utilization": e_util if has_eb else None,
        "total_execution_budget_throttles": throt,
        "total_instructions_attempted": att,
        "total_instructions_executed": exe,
        "total_instructions_blocked_by_budget": blk,
        "total_instructions_rejected_by_energy": rej,
        "throttled_instruction_counts": {
            OP_NAMES[i]: throt_arr[i] for i in range(10) if throt_arr[i] > 0
        },
        "energy_rejected_instruction_counts": {
            OP_NAMES[i]: rej_arr[i] for i in range(10) if rej_arr[i] > 0
        },
        "cumulative_instruction_counts": {
            OP_NAMES[i]: insn_arr[i] for i in range(10) if insn_arr[i] > 0
        },
        "cumulative_virtual_execution_cost": cvc,
        "mean_virtual_cost_per_organism_tick": mvc_tick,
        "mean_virtual_cost_per_organism_lifetime": mvc_life,
        "total_resources_consumed": r_cons,
        "total_resources_replenished": r_repl,
    }


def _verify_c_vs_python_seed(seed: int) -> tuple[int, dict[str, list[dict[str, Any]]]]:
    """Run all 5 conditions for `seed` in BaochipRig RV32 + Python PCG32 V1 and assert parity."""
    elf_path = C_ROOT / "build" / "m214_batch.elf"
    rig = BaochipRig()
    rig.max_insns = 350_000_000
    rig.load_elf(str(elf_path))

    # Stop once after _start zeroes .bss, inject seed, then execute main -> test_done
    ok_init = rig.run("main")
    assert ok_init and not rig.violations, f"seed={seed} crt0 violation: {rig.violations}"
    rig.mu.mem_write(rig.sym("g_m214_seed"), struct.pack("<Q", seed))
    rig.entry = rig.sym("main")
    ok_run = rig.run("test_done")
    assert ok_run and not rig.violations, f"seed={seed} runtime violation: {rig.violations}"

    rep_addr = rig.sym("g_m214_report")
    raw = bytes(rig.mu.mem_read(rep_addr, REP_HEAD_SIZE + 5 * COND_SIZE))
    magic, mask, got_seed = struct.unpack(REP_HEAD_FMT, raw[:REP_HEAD_SIZE])
    assert magic == 0x4D323134, f"Bad magic 0x{magic:08X}"
    assert mask == 0x1F, f"Incomplete mask 0x{mask:X}"
    assert got_seed == seed, f"Seed mismatch {got_seed} != {seed}"

    conds = build_conditions()
    founders = [default_forager_genome(), exploratory_mutator_genome()]
    per_cond: dict[str, dict[str, Any]] = {}

    for c_idx, cond in enumerate(conds):
        off = REP_HEAD_SIZE + c_idx * COND_SIZE
        c_rec = _decode_cond_out(raw[off : off + COND_SIZE])
        assert c_rec["status"] == 0, f"seed={seed} cond={cond.key} status={c_rec['status']}"

        cfg = build_sim_config(seed, cond)
        cfg.prng_backend = PRNG_PCG32_V1
        py_sim = Simulation(cfg, founder_genomes=founders)
        py_sum = py_sim.run()
        py_last = py_sum.tick_history[-1]

        # Strict bit-exact checks for every deterministic state & telemetry counter
        assert (c_rec["rng_state"], c_rec["rng_inc"]) == (py_sim.rng.state, py_sim.rng.inc), (
            f"seed={seed} {cond.key} RNG mismatch"
        )
        assert c_rec["ticks_executed"] == py_sum.ticks_executed
        assert c_rec["extinct_at_tick"] == py_sum.extinct_at_tick
        assert c_rec["final_population"] == py_sum.final_population
        assert c_rec["peak_population"] == py_sum.peak_population
        assert c_rec["total_births"] == py_sum.total_births
        assert c_rec["total_deaths"] == py_sum.total_deaths
        assert c_rec["total_mutations"] == py_sum.total_mutations
        assert c_rec["total_reproduction_attempts"] == py_sum.total_reproduction_attempts
        assert c_rec["reproduction_failures_by_reason"] == {
            k: v for k, v in py_sum.total_reproduction_failures_by_reason.items() if v > 0
        }
        assert c_rec["max_generation_reached"] == py_sum.max_generation_reached
        assert c_rec["max_lineage_depth"] == py_sum.max_lineage_depth
        assert c_rec["lineage_count"] == len(py_sim.lineage.nodes)
        assert c_rec["peak_memory_used_bytes"] == py_sum.peak_memory_used_bytes
        assert c_rec["final_memory_used_bytes"] == py_sum.final_memory_used_bytes
        assert c_rec["total_memory_allocation_failures"] == py_sum.total_memory_allocation_failures
        assert c_rec["total_execution_budget_throttles"] == py_sum.total_execution_budget_throttles
        assert c_rec["total_instructions_attempted"] == py_sum.total_instructions_attempted
        assert c_rec["total_instructions_executed"] == py_sum.total_instructions_executed
        assert c_rec["total_instructions_blocked_by_budget"] == py_sum.total_instructions_blocked_by_budget
        assert c_rec["total_instructions_rejected_by_energy"] == py_sum.total_instructions_rejected_by_energy
        assert c_rec["throttled_instruction_counts"] == {
            k: v for k, v in py_sum.cumulative_throttled_instruction_counts.items() if v > 0
        }
        assert c_rec["energy_rejected_instruction_counts"] == {
            k: v for k, v in py_sum.cumulative_energy_rejected_instruction_counts.items() if v > 0
        }
        assert c_rec["cumulative_virtual_execution_cost"] == py_sum.cumulative_virtual_execution_cost
        assert c_rec["total_resources_consumed"] == py_sum.total_resources_consumed
        assert c_rec["total_resources_replenished"] == py_sum.total_resources_replenished
        assert c_rec["final_unique_genomes"] == py_last.unique_genomes
        assert c_rec["final_genome_length_min"] == py_last.genome_length_min
        assert c_rec["final_genome_length_max"] == py_last.genome_length_max
        assert c_rec["final_genome_length_distribution"] == {
            str(k): v for k, v in py_last.genome_length_distribution.items() if v > 0
        }

        # Derived float tolerances (only on statistical summaries)
        assert abs(c_rec["final_shannon_diversity"] - py_last.shannon_diversity) <= 1e-9
        assert abs(c_rec["final_mean_energy"] - py_last.mean_energy) <= 1e-9
        assert abs(c_rec["final_median_energy"] - py_last.median_energy) <= 1e-12
        assert abs(c_rec["final_mean_genome_length"] - py_last.mean_genome_length) <= 1e-9
        assert abs(c_rec["mean_virtual_cost_per_organism_tick"] - py_sum.mean_virtual_cost_per_organism_tick) <= 1e-9

        c_rec["seed"] = seed
        c_rec["condition"] = cond.key
        c_rec["python_wall_time_ms"] = py_sum.total_measured_wall_time_ms
        per_cond[cond.key] = c_rec

    return rig.insns, per_cond


def _normal_two_sided_p(z: float) -> float:
    return math.erfc(abs(z) / math.sqrt(2.0))


def _paired_wilcoxon_p(deltas: list[float]) -> dict[str, Any]:
    nz = [d for d in deltas if d != 0.0]
    n = len(nz)
    if n == 0:
        return {"n_nonzero": 0, "w_stat": 0.0, "z_stat": 0.0, "p_approx": 1.0}
    abs_sorted = sorted((abs(d), i, d) for i, d in enumerate(nz))
    ranks = [0.0] * n
    tie_adj = 0.0
    i = 0
    while i < n:
        j = i + 1
        while j < n and abs_sorted[j][0] == abs_sorted[i][0]:
            j += 1
        avg_r = (i + 1 + j) / 2.0
        for k in range(i, j):
            ranks[abs_sorted[k][1]] = avg_r
        t = j - i
        if t > 1:
            tie_adj += t * t * t - t
        i = j
    w_pos = sum(r for d, r in zip(nz, ranks) if d > 0.0)
    w_neg = sum(r for d, r in zip(nz, ranks) if d < 0.0)
    w_stat = min(w_pos, w_neg)
    mean_w = n * (n + 1) / 4.0
    var_w = (n * (n + 1) * (2 * n + 1) - tie_adj / 2.0) / 24.0
    if var_w <= 0.0:
        return {"n_nonzero": n, "w_stat": w_stat, "z_stat": 0.0, "p_approx": 1.0}
    z = (w_stat - mean_w) / math.sqrt(var_w)
    return {
        "n_nonzero": n,
        "w_stat": w_stat,
        "z_stat": z,
        "p_approx": min(1.0, _normal_two_sided_p(z)),
    }


def _paired_permutation_p(deltas: list[float], n_perm: int = 100_000, seed: int = 20261216) -> dict[str, Any]:
    obs = abs(mean(deltas))
    if obs == 0.0:
        return {"n_perm": n_perm, "p_value": 1.0, "min_resolution": 1.0 / (n_perm + 1)}
    prng = random.Random(seed)
    n = len(deltas)
    ge_cnt = 0
    for _ in range(n_perm):
        s = 0.0
        for d in deltas:
            s += d if prng.getrandbits(1) else -d
        if abs(s / n) >= obs - 1e-12:
            ge_cnt += 1
    p_val = (ge_cnt + 1) / (n_perm + 1)
    return {"n_perm": n_perm, "exceedances": ge_cnt, "p_value": p_val, "min_resolution": 1.0 / (n_perm + 1)}


def _holm_bonferroni(p_map: dict[str, float]) -> dict[str, float]:
    ordered = sorted(p_map.items(), key=lambda kv: kv[1])
    m = len(ordered)
    adj: dict[str, float] = {}
    prev = 0.0
    for idx, (k, p) in enumerate(ordered):
        val = min(1.0, (m - idx) * p)
        val = max(val, prev)
        prev = val
        adj[k] = val
    return adj


def _paired_stats(base_runs: list[dict[str, Any]], treat_runs: list[dict[str, Any]], seed_list: list[int]) -> dict[str, Any]:
    fields = [
        "final_population",
        "peak_population",
        "total_births",
        "total_deaths",
        "total_mutations",
        "final_mean_genome_length",
        "final_shannon_diversity",
        "max_lineage_depth",
        "peak_memory_used_bytes",
        "cumulative_virtual_execution_cost",
        "mean_virtual_cost_per_organism_tick",
        "final_mean_energy",
        "total_resources_consumed",
    ]
    b_map = {r["seed"]: r for r in base_runs}
    t_map = {r["seed"]: r for r in treat_runs}
    n = len(seed_list)
    t_crit = T_CRIT_975.get(n - 1, 1.96)
    out: dict[str, Any] = {}
    for f in fields:
        deltas = [float(t_map[s][f] - b_map[s][f]) for s in seed_list]
        ds = dist_stats(deltas)
        sd = ds["stdev"]
        se = sd / math.sqrt(n) if n > 0 else 0.0
        ds["ci95_low"] = ds["mean"] - t_crit * se
        ds["ci95_high"] = ds["mean"] + t_crit * se
        ds["cohens_dz"] = (ds["mean"] / sd) if sd > 0.0 else 0.0
        ds["n_positive"] = sum(1 for d in deltas if d > 0)
        ds["n_negative"] = sum(1 for d in deltas if d < 0)
        ds["n_zero"] = sum(1 for d in deltas if d == 0)
        ds["wilcoxon"] = _paired_wilcoxon_p(deltas)
        ds["permutation"] = _paired_permutation_p(deltas, n_perm=50_000, seed=20261216 + len(f))
        out[f] = ds
    return out


def _agg_c_runs(runs: list[dict[str, Any]]) -> dict[str, Any]:
    num_fields = [
        "final_population",
        "peak_population",
        "total_births",
        "total_deaths",
        "total_mutations",
        "total_reproduction_attempts",
        "reproduction_success_rate",
        "final_mean_energy",
        "final_median_energy",
        "final_mean_genome_length",
        "final_genome_length_max",
        "final_unique_genomes",
        "final_genetic_diversity_ratio",
        "final_shannon_diversity",
        "max_generation_reached",
        "max_lineage_depth",
        "peak_memory_used_bytes",
        "final_memory_used_bytes",
        "total_memory_allocation_failures",
        "total_execution_budget_throttles",
        "total_instructions_attempted",
        "total_instructions_executed",
        "total_instructions_blocked_by_budget",
        "total_instructions_rejected_by_energy",
        "cumulative_virtual_execution_cost",
        "mean_virtual_cost_per_organism_tick",
        "mean_virtual_cost_per_organism_lifetime",
        "total_resources_consumed",
        "python_wall_time_ms",
    ]
    agg: dict[str, Any] = {
        "n_seeds": len(runs),
        "survival_count": sum(1 for r in runs if r["survived"]),
        "extinction_count": sum(1 for r in runs if not r["survived"]),
        "survival_rate": sum(1 for r in runs if r["survived"]) / len(runs),
        "metrics": {f: dist_stats([r[f] for r in runs]) for f in num_fields},
    }
    mutils = [r["peak_memory_utilization"] for r in runs if r["peak_memory_utilization"] is not None]
    agg["metrics"]["peak_memory_utilization"] = dist_stats(mutils) if mutils else None
    eutils = [r["mean_execution_budget_utilization"] for r in runs if r["mean_execution_budget_utilization"] is not None]
    agg["metrics"]["mean_execution_budget_utilization"] = dist_stats(eutils) if eutils else None

    rfail: Counter[str] = Counter()
    throt: Counter[str] = Counter()
    rej: Counter[str] = Counter()
    for r in runs:
        rfail.update(r["reproduction_failures_by_reason"])
        throt.update(r["throttled_instruction_counts"])
        rej.update(r["energy_rejected_instruction_counts"])
    agg["reproduction_failure_reasons_total"] = dict(sorted(rfail.items()))
    agg["throttled_instruction_counts_total"] = dict(sorted(throt.items()))
    agg["energy_rejected_instruction_counts_total"] = dict(sorted(rej.items()))
    return agg


def _format_m214_report(payload: dict[str, Any]) -> str:
    aggs = payload["aggregates"]
    paired = payload["paired_vs_A"]
    paired_ce = payload["paired_C_minus_E"]
    holm = payload["primary_shannon_holm_adjusted"]
    cond_keys = [c["key"] for c in payload["conditions"]]
    lines: list[str] = []

    lines.append("# PALIMPSEST Milestone 2.1.4 — 30-Seed Cross-Language Statistical Validation (`PAL_PRNG_PCG32_V1`)\n")
    lines.append(
        f"Executed **{payload['n_seeds']} matched seeds** x **{len(cond_keys)} conditions** = "
        f"**{payload['total_runs_verified']} independent ecosystem runs** (`120` ticks max each) "
        f"in both **RV32 C99 (`BaochipRig`)** and **Python (`Simulation` + `PAL_PRNG_PCG32_V1`)**.\n"
    )
    lines.append(
        "> **Deterministic Conformance Pre-Condition**: Every single reported run passed bit-exact C99-vs-Python "
        f"equality across final PCG32 `(state, inc)`, population, births, deaths, mutations, genomes, cell resources, "
        f"modeled memory usage/peaks, virtual costs, and per-opcode counters prior to statistical aggregation. "
        f"Total RV32 instructions emulated across all runs: `{payload['total_rv32_instructions']:,}` (`0` violations).\n"
    )
    lines.append(
        "> **Provenance Notice**: BaochipRig is a Unicorn RV32 functional emulator. Modeled memory weights (`ASSUMED`) "
        "and asymmetric/capped virtual execution weights (`EXPERIMENTAL`) are software parameters, not physical silicon latency.\n"
    )

    lines.append("## 1. Aggregate Distributions Across Conditions (`mean +- stdev`, `median`)\n")
    lines.append(
        "| Metric | A: Reference | B: Memory (8192 B) | C: Asym Exec (18/tick) | D: Combined | E: Uniform (4/op, 18/tick) |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|")
    lines.append(
        "| Survival | "
        + " | ".join(f"{aggs[k]['survival_count']}/{aggs[k]['n_seeds']}" for k in cond_keys)
        + " |"
    )

    def _f(k: str, m: str, dec: int = 2) -> str:
        s = aggs[k]["metrics"].get(m)
        if s is None:
            return "n/a"
        return f"{s['mean']:.{dec}f} +- {s['stdev']:.{dec}f} (med {s['median']:.{dec}f})"

    for label, key, dec in [
        ("Final population", "final_population", 2),
        ("Peak population", "peak_population", 2),
        ("Total births", "total_births", 2),
        ("Total deaths", "total_deaths", 2),
        ("Total mutations", "total_mutations", 2),
        ("Final mean energy", "final_mean_energy", 2),
        ("Final mean genome len", "final_mean_genome_length", 2),
        ("Final unique genomes", "final_unique_genomes", 2),
        ("Final Shannon entropy (bits)", "final_shannon_diversity", 3),
        ("Max lineage depth", "max_lineage_depth", 2),
        ("Peak memory (bytes)", "peak_memory_used_bytes", 1),
        ("Memory alloc failures", "total_memory_allocation_failures", 1),
        ("Exec throttles", "total_execution_budget_throttles", 1),
        ("Virtual cost / org-tick", "mean_virtual_cost_per_organism_tick", 2),
        ("Cumulative virtual cost", "cumulative_virtual_execution_cost", 1),
        ("Total resources consumed", "total_resources_consumed", 1),
    ]:
        lines.append(f"| {label} | " + " | ".join(_f(c, key, dec) for c in cond_keys) + " |")
    lines.append("")

    lines.append("## 2. Primary Outcome: Final Shannon Diversity (`bits`) Paired Inference\n")
    lines.append(
        "| Comparison | Mean Delta | 95% CI | Cohen's `dz` | Perm `p` (`50,000` iter) | Holm-Adj `p` | Wilcoxon `p` |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|---:|")
    comps = [
        ("B - A (Memory 8192 B)", paired["B_MEMORY_CONSTRAINED"]["final_shannon_diversity"], "B-A"),
        ("C - A (Asymmetric Exec)", paired["C_EXECUTION_CONSTRAINED"]["final_shannon_diversity"], "C-A"),
        ("D - A (Combined Pressure)", paired["D_COMBINED_PRESSURE"]["final_shannon_diversity"], "D-A"),
        ("E - A (Uniform Cap)", paired["E_UNIFORM_CAPPED"]["final_shannon_diversity"], "E-A"),
        ("C - E (Asymmetric Weight Isolation)", paired_ce["final_shannon_diversity"], "C-E"),
    ]
    for label, st, hkey in comps:
        lines.append(
            f"| {label} | {st['mean']:+.4f} +- {st['stdev']:.4f} | "
            f"[{st['ci95_low']:+.4f}, {st['ci95_high']:+.4f}] | "
            f"{st['cohens_dz']:+.3f} | {st['permutation']['p_value']:.5g} | "
            f"{holm[hkey]:.5g} | {st['wilcoxon']['p_approx']:.5g} |"
        )
    lines.append("")

    lines.append("## 3. Exploratory Paired Comparisons (Mean Delta, 95% CI, Permutation `p`)\n")
    lines.append("| Metric | B - A | C - A | D - A | E - A | C - E |")
    lines.append("|---|---:|---:|---:|---:|---:|")
    for label, key, dec in [
        ("Final population", "final_population", 2),
        ("Total births", "total_births", 2),
        ("Total mutations", "total_mutations", 2),
        ("Final mean genome len", "final_mean_genome_length", 2),
        ("Max lineage depth", "max_lineage_depth", 2),
        ("Peak memory (bytes)", "peak_memory_used_bytes", 1),
        ("Cumulative virtual cost", "cumulative_virtual_execution_cost", 1),
        ("Resources consumed", "total_resources_consumed", 1),
    ]:
        row = []
        for s in (
            paired["B_MEMORY_CONSTRAINED"][key],
            paired["C_EXECUTION_CONSTRAINED"][key],
            paired["D_COMBINED_PRESSURE"][key],
            paired["E_UNIFORM_CAPPED"][key],
            paired_ce[key],
        ):
            row.append(
                f"{s['mean']:+.{dec}f} [{s['ci95_low']:+.{dec}f}, {s['ci95_high']:+.{dec}f}] "
                f"(p={s['permutation']['p_value']:.3g})"
            )
        lines.append(f"| {label} | " + " | ".join(row) + " |")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--n-seeds", type=int, default=30)
    parser.add_argument("--start-idx", type=int, default=0)
    parser.add_argument("--count", type=int, default=0)
    parser.add_argument("--workers", type=int, default=8)
    parser.add_argument("--cache-dir", type=str, default="")
    args = parser.parse_args()

    cache_dir = Path(args.cache_dir) if args.cache_dir else None
    if cache_dir is not None:
        cache_dir.mkdir(parents=True, exist_ok=True)

    if args.count > 0:
        seed_list = SEEDS[args.start_idx : args.start_idx + args.count]
    else:
        seed_list = SEEDS[: args.n_seeds]

    pending: list[int] = []
    cached_results: dict[int, tuple[int, dict[str, dict[str, Any]]]] = {}
    for s in seed_list:
        cfile = (cache_dir / f"seed_{s}.json") if cache_dir is not None else None
        if cfile is not None and cfile.exists():
            data = json.loads(cfile.read_text(encoding="utf-8"))
            cached_results[s] = (int(data["insns"]), data["per_cond"])
        else:
            pending.append(s)

    t0 = time.perf_counter()
    print(
        f"M2.1.4 RV32+Python validation: target={len(seed_list)} seeds "
        f"(cached={len(cached_results)}, pending={len(pending)}, workers={args.workers})"
    )

    if pending:
        if args.workers <= 1 or len(pending) == 1:
            new_res = [(_s, _verify_c_vs_python_seed(_s)) for _s in pending]
        else:
            with ProcessPoolExecutor(max_workers=args.workers) as ex:
                new_res = list(zip(pending, ex.map(_verify_c_vs_python_seed, pending)))
        for s, (insns, per_cond) in new_res:
            cached_results[s] = (insns, per_cond)
            if cache_dir is not None:
                (cache_dir / f"seed_{s}.json").write_text(
                    json.dumps({"seed": s, "insns": insns, "per_cond": per_cond}),
                    encoding="utf-8",
                )

    total_insns = 0
    runs_by_cond: dict[str, list[dict[str, Any]]] = {c.key: [] for c in build_conditions()}
    for s in seed_list:
        insns, per_cond = cached_results[s]
        total_insns += insns
        for k, rec in per_cond.items():
            runs_by_cond[k].append(rec)

    wall_s = time.perf_counter() - t0
    conds = build_conditions()
    aggs = {c.key: _agg_c_runs(runs_by_cond[c.key]) for c in conds}
    base_runs = runs_by_cond["A_SOFTWARE_REFERENCE"]
    paired_vs_a = {
        c.key: _paired_stats(base_runs, runs_by_cond[c.key], seed_list)
        for c in conds
        if c.key != "A_SOFTWARE_REFERENCE"
    }
    paired_ce = _paired_stats(runs_by_cond["E_UNIFORM_CAPPED"], runs_by_cond["C_EXECUTION_CONSTRAINED"], seed_list)

    shannon_ps = {
        "B-A": paired_vs_a["B_MEMORY_CONSTRAINED"]["final_shannon_diversity"]["permutation"]["p_value"],
        "C-A": paired_vs_a["C_EXECUTION_CONSTRAINED"]["final_shannon_diversity"]["permutation"]["p_value"],
        "D-A": paired_vs_a["D_COMBINED_PRESSURE"]["final_shannon_diversity"]["permutation"]["p_value"],
        "E-A": paired_vs_a["E_UNIFORM_CAPPED"]["final_shannon_diversity"]["permutation"]["p_value"],
        "C-E": paired_ce["final_shannon_diversity"]["permutation"]["p_value"],
    }
    holm = _holm_bonferroni(shannon_ps)

    payload = {
        "milestone": "M2.1.4",
        "prng_backend": PRNG_PCG32_V1,
        "n_seeds": len(seed_list),
        "total_runs_verified": len(seed_list) * len(conds),
        "total_rv32_instructions": total_insns,
        "wall_seconds": wall_s,
        "seeds": seed_list,
        "conditions": [
            {
                "key": c.key,
                "label": c.label,
                "description": c.description,
                "memory_budget_bytes": c.memory_budget.total_budget_bytes if c.memory_budget else None,
                "execution_budget_per_tick": c.execution_profile.virtual_budget_per_tick,
            }
            for c in conds
        ],
        "provenance": build_provenance_manifest(conds),
        "aggregates": aggs,
        "paired_vs_A": paired_vs_a,
        "paired_C_minus_E": paired_ce,
        "primary_shannon_holm_adjusted": holm,
        "runs": runs_by_cond,
    }

    if len(seed_list) == 30:
        rep_dir = PAL_ROOT / "experiments" / "reports"
        (rep_dir / "m214_results.json").write_text(json.dumps(payload, indent=2), encoding="utf-8")
        (rep_dir / "m214_report.md").write_text(_format_m214_report(payload), encoding="utf-8")
        print(f"Wrote m214_results.json and m214_report.md in {wall_s:.2f}s ({total_insns:,} RV32 insns)")
    else:
        print(f"Smoke test ({len(seed_list)} seeds) PASSED bit-exact C==Python in {wall_s:.2f}s ({total_insns:,} RV32 insns)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
