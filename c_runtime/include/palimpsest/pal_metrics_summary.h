#ifndef PALIMPSEST_PAL_METRICS_SUMMARY_H
#define PALIMPSEST_PAL_METRICS_SUMMARY_H

#include "pal_metrics.h"

/*
 * Optional floating-point derived summaries computed OUTSIDE pal_sim_step.
 * Uses <math.h> (log2); core simulation runtime modules have zero -lm dependency.
 */

typedef struct {
    double mean_energy;
    double median_energy;
    double mean_genome_length;
    double genetic_diversity_ratio;
    double shannon_diversity;
    double mean_age_living;
    double mean_lifespan_deceased;
    double memory_utilization;
    double execution_budget_utilization;
    double mean_virtual_cost_per_organism;
    uint8_t has_memory_utilization;
    uint8_t has_execution_utilization;
    uint8_t _pad[6];
} pal_tick_summary_t;

typedef struct {
    double mean_lifespan_deceased;
    double peak_memory_utilization;
    double mean_execution_budget_utilization;
    double mean_virtual_cost_per_organism_tick;
    double mean_virtual_cost_per_organism_lifetime;
    double gen_mean_lifespan_deceased[PAL_MAX_GEN_COHORTS];
    uint8_t has_peak_memory_utilization;
    uint8_t has_mean_execution_utilization;
    uint8_t _pad[6];
} pal_run_float_summary_t;

pal_status_t pal_metrics_summarize_tick(const pal_tick_metrics_t *tm, pal_tick_summary_t *out_summary);
pal_status_t pal_metrics_summarize_run(
    const pal_run_summary_t *rs,
    const pal_tick_metrics_t *tick_history,
    size_t tick_count,
    pal_run_float_summary_t *out_summary
);

#endif /* PALIMPSEST_PAL_METRICS_SUMMARY_H */
