"""Milestone 1.2.2 statistical validation, throughput-isolation analysis, and determinism checks.

Reads raw per-seed records from experiments/reports/m12_results.json, recomputes paired statistics
and multiple-comparison adjustments (Holm-Bonferroni and Bonferroni), writes
experiments/reports/m122_validation.json, and appends Section 6 to m12_report.md.
"""

from __future__ import annotations

import json
import math
from pathlib import Path
import random
from statistics import mean, median, stdev
import sys
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
if str(SRC) not in sys.path:
    sys.path.insert(0, str(SRC))
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from palimpsest import Simulation, default_forager_genome  # noqa: E402
from experiments.run_m12_experiments import (  # noqa: E402
    build_conditions,
    build_sim_config,
    exploratory_mutator_genome,
)

T_CRIT_29 = 2.045229642132703  # exact two-tailed t_{0.975, 29}
N_PERM = 100_000
N_BOOT = 20_000
PERM_MIN_P = 1.0 / (N_PERM + 1)  # 9.9999e-06 non-zero Phipson-Smyth bound


def _student_t_pdf(x: float, df: int) -> float:
    log_c = (
        math.lgamma((df + 1) / 2.0)
        - math.lgamma(df / 2.0)
        - 0.5 * math.log(df * math.pi)
    )
    return math.exp(log_c - ((df + 1) / 2.0) * math.log1p((x * x) / df))


def student_t_two_sided_p(t_abs: float, df: int) -> float:
    if t_abs == 0.0:
        return 1.0
    n = 2000
    h = t_abs / n
    s = _student_t_pdf(0.0, df) + _student_t_pdf(t_abs, df)
    for i in range(1, n):
        w = 4.0 if (i % 2 == 1) else 2.0
        s += w * _student_t_pdf(i * h, df)
    return max(0.0, min(1.0, 1.0 - 2.0 * (h / 3.0) * s))


def wilcoxon_signed_rank(diffs: list[float]) -> dict[str, float]:
    nz = [d for d in diffs if abs(d) > 1e-12]
    n = len(nz)
    if n == 0:
        return {"n_nz": 0.0, "w_plus": 0.0, "w_minus": 0.0, "z": 0.0, "p_value": 1.0, "rank_biserial": 0.0}

    abs_vals = sorted((abs(d), 1 if d > 0 else -1) for d in nz)
    ranks: list[float] = [0.0] * n
    tie_adj = 0.0
    i = 0
    while i < n:
        j = i + 1
        while j < n and abs(abs_vals[j][0] - abs_vals[i][0]) <= 1e-12:
            j += 1
        avg_rank = (i + 1 + j) / 2.0
        for k in range(i, j):
            ranks[k] = avg_rank
        t_cnt = j - i
        if t_cnt > 1:
            tie_adj += t_cnt**3 - t_cnt
        i = j

    w_plus = sum(r for r, (_, sgn) in zip(ranks, abs_vals) if sgn > 0)
    w_minus = sum(r for r, (_, sgn) in zip(ranks, abs_vals) if sgn < 0)
    total_rank = n * (n + 1) / 2.0
    mean_w = total_rank / 2.0
    var_w = (n * (n + 1) * (2 * n + 1) - tie_adj / 2.0) / 24.0
    if var_w <= 0.0:
        return {"n_nz": float(n), "w_plus": w_plus, "w_minus": w_minus, "z": 0.0, "p_value": 1.0, "rank_biserial": 0.0}

    sd_w = math.sqrt(var_w)
    diff_w = w_plus - mean_w
    z = (abs(diff_w) - 0.5) / sd_w if abs(diff_w) > 0.5 else 0.0
    if diff_w < 0:
        z = -z
    p_val = math.erfc(abs(z) / math.sqrt(2.0))
    return {
        "n_nz": float(n),
        "w_plus": w_plus,
        "w_minus": w_minus,
        "z": z,
        "p_value": p_val,
        "rank_biserial": (w_plus - w_minus) / total_rank,
    }


def sign_flip_permutation(diffs: list[float], resamples: int = N_PERM, seed: int = 2026122) -> dict[str, Any]:
    obs = abs(mean(diffs))
    if obs == 0.0:
        return {
            "resamples": resamples,
            "ge_count": resamples,
            "resolution": PERM_MIN_P,
            "min_positive_p": PERM_MIN_P,
            "p_value": 1.0,
            "is_at_lower_bound": False,
        }
    rng = random.Random(seed)
    n = len(diffs)
    ge_count = 0
    for _ in range(resamples):
        s = sum(d if rng.random() < 0.5 else -d for d in diffs)
        if abs(s / n) >= obs - 1e-12:
            ge_count += 1
    p_val = (ge_count + 1) / (resamples + 1)
    return {
        "resamples": resamples,
        "ge_count": ge_count,
        "resolution": PERM_MIN_P,
        "min_positive_p": PERM_MIN_P,
        "p_value": p_val,
        "is_at_lower_bound": ge_count == 0,
    }


def bootstrap_ci(diffs: list[float], resamples: int = N_BOOT, seed: int = 54321) -> list[float]:
    rng = random.Random(seed)
    n = len(diffs)
    means = sorted(mean(rng.choices(diffs, k=n)) for _ in range(resamples))
    return [means[int(0.025 * resamples)], means[int(0.975 * resamples)]]


def holm_bonferroni(p_values: list[float]) -> list[float]:
    m = len(p_values)
    order = sorted(range(m), key=lambda idx: p_values[idx])
    adj = [0.0] * m
    running_max = 0.0
    for rank, orig_idx in enumerate(order):
        scaled = (m - rank) * p_values[orig_idx]
        running_max = max(running_max, scaled)
        adj[orig_idx] = min(1.0, running_max)
    return adj


def analyze_contrast(base_runs: list[dict[str, Any]], treat_runs: list[dict[str, Any]], seeds: list[int], metric: str) -> dict[str, Any]:
    base_by_seed = {r["seed"]: r for r in base_runs}
    treat_by_seed = {r["seed"]: r for r in treat_runs}
    diffs = [float(treat_by_seed[s][metric]) - float(base_by_seed[s][metric]) for s in seeds]
    d_mean = mean(diffs)
    d_med = median(diffs)
    d_sd = stdev(diffs)
    d_se = d_sd / math.sqrt(len(diffs))
    t_ci = [d_mean - T_CRIT_29 * d_se, d_mean + T_CRIT_29 * d_se]
    b_ci = bootstrap_ci(diffs)
    t_stat = d_mean / d_se if d_se > 0 else 0.0
    p_t = student_t_two_sided_p(abs(t_stat), len(diffs) - 1) if d_se > 0 else 1.0
    w = wilcoxon_signed_rank(diffs)
    perm = sign_flip_permutation(diffs)
    dz = d_mean / d_sd if d_sd > 0 else 0.0
    gz = dz * (1.0 - 3.0 / (4.0 * (len(diffs) - 1) - 1.0))
    return {
        "n": len(diffs),
        "mean_diff": d_mean,
        "median_diff": d_med,
        "sd_diff": d_sd,
        "se_diff": d_se,
        "min_diff": min(diffs),
        "max_diff": max(diffs),
        "t_ci_95": t_ci,
        "bootstrap_ci_95": b_ci,
        "t_stat": t_stat,
        "p_t": p_t,
        "wilcoxon": w,
        "permutation": perm,
        "cohens_dz": dz,
        "hedges_gz": gz,
        "n_positive": sum(1 for d in diffs if d > 0),
        "n_negative": sum(1 for d in diffs if d < 0),
        "n_zero": sum(1 for d in diffs if d == 0),
    }


def verify_independent_memory_and_determinism() -> list[dict[str, Any]]:
    conditions = build_conditions()
    founders = [default_forager_genome(), exploratory_mutator_genome()]
    checks: list[dict[str, Any]] = []

    for cond in conditions:
        for seed in (20261215, 1001):
            cfg1 = build_sim_config(seed, cond)
            cfg2 = build_sim_config(seed, cond)
            sim1 = Simulation(cfg1, founders)
            sim2 = Simulation(cfg2, founders)
            observed_running_peak = sim1.peak_memory_used_bytes

            while sim1.current_tick < cfg1.ticks:
                if cfg1.stop_on_extinction and len(sim1.living) == 0:
                    break
                m1 = sim1.step()
                m2 = sim2.step()

                expected_end_mem = (
                    512
                    + len(sim1.living) * 64
                    + sum(len(o.genome) for o in sim1.living) * 4
                    + len(sim1.organisms) * 24
                )
                assert m1.memory_used_bytes == expected_end_mem
                assert m1.peak_memory_used_bytes_tick >= m1.memory_used_bytes
                observed_running_peak = max(observed_running_peak, m1.peak_memory_used_bytes_tick)
                assert sim1.peak_memory_used_bytes == observed_running_peak
                assert len(sim1.organisms) == len(sim1.lineage.nodes)
                assert [o.organism_id for o in sim1.organisms] == list(range(1, len(sim1.organisms) + 1))

                if cond.memory_budget and cond.memory_budget.total_budget_bytes is not None:
                    assert m1.peak_memory_used_bytes_tick <= cond.memory_budget.total_budget_bytes

                assert m1.instructions_attempted_tick == (
                    m1.instructions_executed_tick
                    + m1.instructions_blocked_by_budget_tick
                    + m1.instructions_rejected_by_energy_tick
                )
                assert m1.population == m2.population
                assert m1.births == m2.births
                assert m1.deaths == m2.deaths
                assert m1.memory_used_bytes == m2.memory_used_bytes
                assert m1.peak_memory_used_bytes_tick == m2.peak_memory_used_bytes_tick
                assert m1.instructions_attempted_tick == m2.instructions_attempted_tick
                assert m1.instructions_blocked_by_budget_tick == m2.instructions_blocked_by_budget_tick
                assert m1.throttled_instruction_counts_tick == m2.throttled_instruction_counts_tick
                assert m1.shannon_diversity == m2.shannon_diversity

            checks.append(
                {
                    "condition": cond.key,
                    "seed": seed,
                    "ticks": sim1.current_tick,
                    "organisms_allocated": len(sim1.organisms),
                    "peak_memory_used_bytes": sim1.peak_memory_used_bytes,
                    "final_memory_used_bytes": sim1.final_memory_used_bytes,
                    "status": "PASSED",
                }
            )
    return checks


def main() -> None:
    results_path = ROOT / "experiments" / "reports" / "m12_results.json"
    report_path = ROOT / "experiments" / "reports" / "m12_report.md"
    data = json.loads(results_path.read_text(encoding="utf-8"))
    seeds: list[int] = data["seeds"]
    runs = data["runs"]

    # Recompute raw-to-aggregate integrity & execution conservation checks
    max_agg_err = 0.0
    for ckey, cond_runs in runs.items():
        assert [r["seed"] for r in cond_runs] == seeds
        for r in cond_runs:
            assert r["total_instructions_attempted"] == (
                r["total_instructions_executed"]
                + r["total_instructions_blocked_by_budget"]
                + r["total_instructions_rejected_by_energy"]
            )
            assert sum(r["throttled_instruction_counts"].values()) == r["total_instructions_blocked_by_budget"]
            assert r["total_instructions_blocked_by_budget"] == r["total_execution_budget_throttles"]
        for metric_name, rep in data["aggregates"][ckey]["metrics"].items():
            if rep is None:
                continue
            vals = [float(r[metric_name]) for r in cond_runs]
            max_agg_err = max(max_agg_err, abs(mean(vals) - rep["mean"]), abs(stdev(vals) - rep["stdev"]))

    assert max_agg_err <= 1e-11, f"Aggregate mismatch: {max_agg_err}"

    contrasts = [
        ("E_minus_A", "A_SOFTWARE_REFERENCE", "E_UNIFORM_CAPPED", "Throughput cap vs unconstrained baseline"),
        ("C_minus_E", "E_UNIFORM_CAPPED", "C_EXECUTION_CONSTRAINED", "Asymmetric cost weighting under equal 18/tick cap"),
        ("C_minus_A", "A_SOFTWARE_REFERENCE", "C_EXECUTION_CONSTRAINED", "Total asymmetric execution treatment vs A"),
        ("B_minus_A", "A_SOFTWARE_REFERENCE", "B_MEMORY_CONSTRAINED", "Memory budget (8192 B) vs A"),
        ("D_minus_A", "A_SOFTWARE_REFERENCE", "D_COMBINED_PRESSURE", "Combined memory + asymmetric execution vs A"),
    ]

    primary_outcome = "final_shannon_diversity"
    exploratory_outcomes = [
        "final_population",
        "peak_population",
        "total_births",
        "total_deaths",
        "total_mutations",
        "reproduction_success_rate",
        "final_mean_genome_length",
        "final_unique_genomes",
        "max_lineage_depth",
        "peak_memory_used_bytes",
        "mean_virtual_cost_per_organism_tick",
        "total_instructions_attempted",
        "total_instructions_executed",
        "total_instructions_blocked_by_budget",
    ]

    primary_stats: dict[str, Any] = {}
    exploratory_stats: dict[str, Any] = {}

    for c_key, base_k, treat_k, desc in contrasts:
        primary_stats[c_key] = {
            "description": desc,
            "base": base_k,
            "treatment": treat_k,
            **analyze_contrast(runs[base_k], runs[treat_k], seeds, primary_outcome),
        }
        exploratory_stats[c_key] = {
            m: analyze_contrast(runs[base_k], runs[treat_k], seeds, m) for m in exploratory_outcomes
        }

    # Multiple-comparison corrections on PRIMARY outcome (final_shannon_diversity)
    # Family 1: The 2 focal mechanistic contrasts [E_minus_A, C_minus_E] (m=2)
    focal_keys = ["E_minus_A", "C_minus_E"]
    holm_focal_t = holm_bonferroni([primary_stats[k]["p_t"] for k in focal_keys])
    holm_focal_w = holm_bonferroni([primary_stats[k]["wilcoxon"]["p_value"] for k in focal_keys])
    holm_focal_perm = holm_bonferroni([primary_stats[k]["permutation"]["p_value"] for k in focal_keys])
    for idx, k in enumerate(focal_keys):
        primary_stats[k]["mc_focal_m2"] = {
            "bonferroni_p_t": min(1.0, 2 * primary_stats[k]["p_t"]),
            "holm_p_t": holm_focal_t[idx],
            "holm_p_wilcoxon": holm_focal_w[idx],
            "holm_p_perm": holm_focal_perm[idx],
        }

    # Family 2: All 5 contrasts across A..E (m=5)
    all_keys = [c[0] for c in contrasts]
    holm_all_t = holm_bonferroni([primary_stats[k]["p_t"] for k in all_keys])
    holm_all_w = holm_bonferroni([primary_stats[k]["wilcoxon"]["p_value"] for k in all_keys])
    holm_all_perm = holm_bonferroni([primary_stats[k]["permutation"]["p_value"] for k in all_keys])
    for idx, k in enumerate(all_keys):
        primary_stats[k]["mc_family_m5"] = {
            "bonferroni_p_t": min(1.0, 5 * primary_stats[k]["p_t"]),
            "holm_p_t": holm_all_t[idx],
            "holm_p_wilcoxon": holm_all_w[idx],
            "holm_p_perm": holm_all_perm[idx],
        }

    determinism_checks = verify_independent_memory_and_determinism()

    validation_payload = {
        "milestone": "M1.2.2",
        "n_seeds": len(seeds),
        "raw_aggregate_max_abs_err": max_agg_err,
        "permutation_resamples": N_PERM,
        "permutation_min_positive_p": PERM_MIN_P,
        "bootstrap_resamples": N_BOOT,
        "primary_outcome": primary_outcome,
        "primary_comparisons": primary_stats,
        "exploratory_outcomes": exploratory_outcomes,
        "exploratory_comparisons": exploratory_stats,
        "independent_determinism_and_memory_checks": determinism_checks,
        "statistical_assumptions_note": (
            "Paired t-tests and t-intervals assume approximate normality of paired differences and are reported "
            "alongside distribution-free Monte Carlo sign-flip permutation tests (B=100,000, non-zero bound "
            "p >= 1/(B+1) = 9.9999e-06) and tie-corrected Wilcoxon signed-rank tests. Sample skewness alone does "
            "not establish normality. Design covers five specific conditions (A-E) and is not a full factorial cross."
        ),
    }

    val_json_path = ROOT / "experiments" / "reports" / "m122_validation.json"
    val_json_path.write_text(json.dumps(validation_payload, indent=2), encoding="utf-8")

    # Append clean Section 6 to m12_report.md (idempotently replacing any existing Section 6)
    base_md = report_path.read_text(encoding="utf-8")
    marker = "\n## 6. M1.2.2 Statistical Validation"
    if marker in base_md:
        base_md = base_md[: base_md.index(marker)]

    lines: list[str] = [base_md.rstrip(), "", "## 6. M1.2.2 Statistical Validation & Mechanistic Isolation", ""]
    lines.append(
        "Recomputed from raw per-seed records in `m12_results.json` (`n = 30`, `df = 29`; "
        f"max aggregate discrepancy `{max_agg_err:.1e}`). "
        f"Monte Carlo sign-flip permutation uses `B = {N_PERM:,}` resamples (`p = (c + 1)/(B + 1)` "
        f"with resolution and non-zero lower bound `{PERM_MIN_P:.5e}`). Sample skewness is not treated as proof of normality.\n"
    )
    lines.append("### 6.1 Primary Outcome: Final Shannon Entropy (`final_shannon_diversity`, bits)\n")
    lines.append(
        "| Contrast | Mean Diff (SD) | 95% $t$-CI | Bootstrap 95% CI | Cohen $d_z$ | $p_t$ | Wilcoxon $p_W$ | $p_{\\text{perm}}$ (`ge_count`) | Holm $p_{\\text{perm}}$ (`m=2` / `m=5`) |"
    )
    lines.append("|---|---:|---|---|---:|---:|---:|---:|---:|")
    for k in all_keys:
        st = primary_stats[k]
        perm = st["permutation"]
        p_txt = f"{perm['p_value']:.2e} ({perm['ge_count']})"
        mc2 = st.get("mc_focal_m2", {}).get("holm_p_perm")
        mc5 = st["mc_family_m5"]["holm_p_perm"]
        mc_str = f"{mc2:.2e} / {mc5:.2e}" if mc2 is not None else f"— / {mc5:.2e}"
        lines.append(
            f"| `{k}` | `{st['mean_diff']:+.3f}` (`{st['sd_diff']:.3f}`) "
            f"| `[{st['t_ci_95'][0]:+.3f}, {st['t_ci_95'][1]:+.3f}]` "
            f"| `[{st['bootstrap_ci_95'][0]:+.3f}, {st['bootstrap_ci_95'][1]:+.3f}]` "
            f"| `{st['cohens_dz']:+.3f}` | `{st['p_t']:.2e}` | `{st['wilcoxon']['p_value']:.2e}` "
            f"| `{p_txt}` | `{mc_str}` |"
        )
    lines.append("")

    lines.append("### 6.2 Exploratory Mechanistic Contrasts (`E - A` vs `C - E`, Uncorrected)\n")
    lines.append("| Metric (Exploratory) | E − A (Throughput Cap) | $d_z$ (`E−A`) | C − E (Asymmetric Weighting) | $d_z$ (`C−E`) | $p_{\\text{perm}}$ (`C−E`) |")
    lines.append("|---|---:|---:|---:|---:|---:|")
    for m in [
        "final_population",
        "total_births",
        "total_mutations",
        "reproduction_success_rate",
        "final_mean_genome_length",
        "final_unique_genomes",
        "max_lineage_depth",
        "total_instructions_executed",
        "total_instructions_blocked_by_budget",
    ]:
        ea = exploratory_stats["E_minus_A"][m]
        ce = exploratory_stats["C_minus_E"][m]
        lines.append(
            f"| `{m}` | `{ea['mean_diff']:+.3f}` (`{ea['sd_diff']:.3f}`) | `{ea['cohens_dz']:+.3f}` "
            f"| `{ce['mean_diff']:+.3f}` (`{ce['sd_diff']:.3f}`) | `{ce['cohens_dz']:+.3f}` | `{ce['permutation']['p_value']:.2e}` |"
        )
    lines.append("")
    lines.append("### 6.3 Evidence Boundaries (M1.2.2)\n")
    lines.append("- **Documented Dabao specs (`DOCUMENTED`)**: `2,097,152 B` SRAM (`dabao-sdk/bao1x.ld`), memory regions, boot1 protocol.")
    lines.append("- **Assumed memory weights (`ASSUMED`)**: `512 B` static, `64 B/org`, `4 B/inst`, `24 B/lineage node` append-only stress arena (`8192 B` `EXPERIMENTAL` cap != physical SRAM).")
    lines.append("- **Experimental execution profiles (`EXPERIMENTAL`)**: Condition C asymmetric costs (`1..10`) and Condition E uniform costs (`4/op`), both under `18`-unit/tick cap.")
    lines.append("- **Software observations (`MEASURED` / simulated)**: Host wall time (`ms`), paired outcomes across A–E, exact intra-tick transient memory peaks, and per-opcode throttle telemetry.")
    lines.append("- **Emulator-supported behavior (M0.2)**: Unicorn RV32 execution, SRAM/selected RRAM write sequence validation, CSR `0xBC0`/`0xFC0`, UART capture ([emulator_capability_matrix.md](file:///C:/Users/Moiz/Desktop/PALIMPSEST/docs/emulator_capability_matrix.md)).")
    lines.append("- **Unknown physical measurements (`UNKNOWN`)**: Silicon `mcycle` instruction timings, power/energy draw, TRNG entropy rate, BIO execution, USB CDC throughput, physical ReRAM persistence.")
    lines.append("")

    report_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote M1.2.2 validation JSON to: {val_json_path}")
    print(f"Updated M1.2 report with Section 6 at: {report_path}")
    for k in focal_keys:
        st = primary_stats[k]
        print(
            f"[PRIMARY {k}] d={st['mean_diff']:+.4f} (SD={st['sd_diff']:.4f}) "
            f"tCI={st['t_ci_95']} bootCI={st['bootstrap_ci_95']} "
            f"dz={st['cohens_dz']:+.3f} p_t={st['p_t']:.3e} p_W={st['wilcoxon']['p_value']:.3e} "
            f"p_perm={st['permutation']['p_value']:.5e} (ge={st['permutation']['ge_count']}/{N_PERM}) "
            f"Holm_m2_perm={st['mc_focal_m2']['holm_p_perm']:.5e} Holm_m5_perm={st['mc_family_m5']['holm_p_perm']:.5e}"
        )


if __name__ == "__main__":
    main()
