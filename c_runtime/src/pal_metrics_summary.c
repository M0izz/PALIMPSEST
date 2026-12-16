#include "palimpsest/pal_metrics_summary.h"

/*
 * Freestanding IEEE-754 binary64 log2(x) for x > 0 without <math.h> / libm __errno.
 * Range reduces m into [sqrt(0.5), sqrt(2)] via exact powers of 2, then evaluates
 * ln(m) = 2 * sum_{j=0..8} u^(2j+1)/(2j+1) where u = (m - 1)/(m + 1), |u| <= 0.1716.
 */
static double pal_freestanding_log2(double x) {
    static const double k_sqrt2 = 1.41421356237309504880;
    static const double k_inv_ln2 = 1.44269504088896340736;
    int32_t k = 0;
    double m = x;
    double u;
    double u2;
    double term;
    double sum;
    uint32_t j;

    if (m <= 0.0) {
        return 0.0;
    }
    while (m >= 2.0) {
        m *= 0.5;
        k += 1;
    }
    while (m < 1.0) {
        m *= 2.0;
        k -= 1;
    }
    if (m > k_sqrt2) {
        m *= 0.5;
        k += 1;
    }

    u = (m - 1.0) / (m + 1.0);
    u2 = u * u;
    term = u;
    sum = u;
    for (j = 1U; j <= 9U; ++j) {
        term *= u2;
        sum += term / (double)(2U * j + 1U);
    }
    return (double)k + (2.0 * sum) * k_inv_ln2;
}

pal_status_t pal_metrics_summarize_tick(const pal_tick_metrics_t *tm, pal_tick_summary_t *out_summary) {
    size_t i;
    double shannon = 0.0;

    if (tm == NULL || out_summary == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    out_summary->mean_energy = 0.0;
    out_summary->median_energy = 0.0;
    out_summary->mean_genome_length = 0.0;
    out_summary->genetic_diversity_ratio = 0.0;
    out_summary->shannon_diversity = 0.0;
    out_summary->mean_age_living = 0.0;
    out_summary->mean_lifespan_deceased = 0.0;
    out_summary->memory_utilization = 0.0;
    out_summary->execution_budget_utilization = 0.0;
    out_summary->mean_virtual_cost_per_organism = 0.0;
    out_summary->has_memory_utilization = tm->has_memory_budget;
    out_summary->has_execution_utilization = tm->has_execution_budget;
    for (i = 0U; i < 6U; ++i) {
        out_summary->_pad[i] = 0U;
    }

    if (tm->population > 0U) {
        double pop = (double)tm->population;
        out_summary->mean_energy = (double)tm->energy_sum / pop;
        out_summary->median_energy = (double)tm->median_energy_x2 / 2.0;
        out_summary->mean_genome_length = (double)tm->genome_length_sum / pop;
        out_summary->genetic_diversity_ratio = (double)tm->unique_genomes / pop;
        out_summary->mean_age_living = (double)tm->living_age_sum / pop;

        for (i = 0U; i < (size_t)tm->unique_genomes && i < (size_t)PAL_MAX_POPULATION; ++i) {
            if (tm->unique_genome_counts[i] > 0U) {
                double p = (double)tm->unique_genome_counts[i] / pop;
                shannon -= p * pal_freestanding_log2(p);
            }
        }
        out_summary->shannon_diversity = shannon;
    }

    if (tm->deceased_count_total > 0U) {
        out_summary->mean_lifespan_deceased =
            (double)tm->deceased_age_sum_total / (double)tm->deceased_count_total;
    }

    if (tm->has_memory_budget != 0U) {
        out_summary->memory_utilization = (tm->memory_budget_bytes > 0U)
                                              ? ((double)tm->memory_used_bytes / (double)tm->memory_budget_bytes)
                                              : 1.0;
    }

    if (tm->has_execution_budget != 0U) {
        if (tm->executing_organisms > 0U && tm->execution_budget_per_tick > 0U) {
            double denom = (double)tm->executing_organisms * (double)tm->execution_budget_per_tick;
            out_summary->execution_budget_utilization = (double)tm->tick_virtual_cost / denom;
        }
    }

    if (tm->executing_organisms > 0U) {
        out_summary->mean_virtual_cost_per_organism =
            (double)tm->tick_virtual_cost / (double)tm->executing_organisms;
    }

    return PAL_OK;
}

pal_status_t pal_metrics_summarize_run(
    const pal_run_summary_t *rs,
    const pal_tick_metrics_t *tick_history,
    size_t tick_count,
    pal_run_float_summary_t *out_summary
) {
    size_t i;

    if (rs == NULL || out_summary == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (tick_count > 0U && tick_history == NULL) {
        return PAL_ERR_NULL_ARG;
    }

    out_summary->mean_lifespan_deceased = 0.0;
    out_summary->peak_memory_utilization = 0.0;
    out_summary->mean_execution_budget_utilization = 0.0;
    out_summary->mean_virtual_cost_per_organism_tick = 0.0;
    out_summary->mean_virtual_cost_per_organism_lifetime = 0.0;
    out_summary->has_peak_memory_utilization = rs->has_memory_budget;
    out_summary->has_mean_execution_utilization = rs->has_execution_budget;
    for (i = 0U; i < 6U; ++i) {
        out_summary->_pad[i] = 0U;
    }
    for (i = 0U; i < (size_t)PAL_MAX_GEN_COHORTS; ++i) {
        out_summary->gen_mean_lifespan_deceased[i] = 0.0;
        if (rs->cohorts[i].deceased_count > 0U) {
            out_summary->gen_mean_lifespan_deceased[i] =
                (double)rs->cohorts[i].deceased_age_sum / (double)rs->cohorts[i].deceased_count;
        }
    }

    if (rs->deceased_count_total > 0U) {
        out_summary->mean_lifespan_deceased =
            (double)rs->deceased_age_sum_total / (double)rs->deceased_count_total;
    }

    if (rs->has_memory_budget != 0U) {
        out_summary->peak_memory_utilization = (rs->memory_budget_bytes > 0U)
                                                   ? ((double)rs->peak_memory_used_bytes / (double)rs->memory_budget_bytes)
                                                   : 1.0;
    }

    if (rs->total_organisms_created > 0U) {
        out_summary->mean_virtual_cost_per_organism_lifetime =
            (double)rs->lifetime_virtual_cost_all_orgs / (double)rs->total_organisms_created;
    }

    if (tick_count > 0U) {
        double vcost_sum = 0.0;
        double util_sum = 0.0;
        size_t util_cnt = 0U;
        for (i = 0U; i < tick_count; ++i) {
            pal_tick_summary_t ts;
            pal_status_t st = pal_metrics_summarize_tick(&tick_history[i], &ts);
            if (st != PAL_OK) {
                return st;
            }
            vcost_sum += ts.mean_virtual_cost_per_organism;
            if (ts.has_execution_utilization != 0U) {
                util_sum += ts.execution_budget_utilization;
                util_cnt += 1U;
            }
        }
        out_summary->mean_virtual_cost_per_organism_tick = vcost_sum / (double)tick_count;
        if (util_cnt > 0U) {
            out_summary->mean_execution_budget_utilization = util_sum / (double)util_cnt;
        }
    }

    return PAL_OK;
}
