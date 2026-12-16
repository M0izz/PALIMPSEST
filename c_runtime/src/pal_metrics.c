#include "palimpsest/pal_metrics.h"

void pal_tick_metrics_zero(pal_tick_metrics_t *tm) {
    size_t i;
    if (tm == NULL) {
        return;
    }
    tm->tick = 0U;
    tm->population = 0U;
    tm->births = 0U;
    tm->deaths = 0U;
    tm->deaths_by_energy = 0U;
    tm->deaths_by_lifespan = 0U;
    tm->energy_sum = 0;
    tm->median_energy_x2 = 0;
    tm->genome_length_min = 0U;
    tm->genome_length_max = 0U;
    tm->genome_length_sum = 0U;
    for (i = 0U; i <= (size_t)PAL_MAX_GENOME_LEN; ++i) {
        tm->genome_length_distribution[i] = 0U;
    }
    tm->unique_genomes = 0U;
    for (i = 0U; i < (size_t)PAL_MAX_POPULATION; ++i) {
        tm->unique_genome_counts[i] = 0U;
    }
    tm->living_age_sum = UINT64_C(0);
    tm->deceased_count_total = 0U;
    tm->deceased_age_sum_total = UINT64_C(0);
    tm->max_generation_living = 0U;
    tm->max_lineage_depth = 0U;
    for (i = 0U; i < (size_t)PAL_NUM_OPCODES; ++i) {
        tm->instruction_counts[i] = 0U;
        tm->throttled_instruction_counts_tick[i] = 0U;
        tm->energy_rejected_instruction_counts_tick[i] = 0U;
    }
    tm->tick_virtual_cost = 0U;
    tm->cumulative_virtual_cost = UINT64_C(0);
    tm->resources_consumed_tick = 0U;
    tm->resources_replenished_tick = 0U;
    tm->total_env_resources = UINT64_C(0);
    tm->memory_used_bytes = 0U;
    tm->peak_memory_used_bytes_tick = 0U;
    tm->memory_budget_bytes = 0U;
    tm->has_memory_budget = 0U;
    tm->has_execution_budget = 0U;
    tm->_pad0[0] = 0U;
    tm->_pad0[1] = 0U;
    tm->memory_allocation_failures_cumulative = 0U;
    tm->execution_budget_per_tick = 0U;
    tm->executing_organisms = 0U;
    tm->execution_budget_throttles_tick = 0U;
    tm->instructions_attempted_tick = 0U;
    tm->instructions_executed_tick = 0U;
    tm->instructions_blocked_by_budget_tick = 0U;
    tm->instructions_rejected_by_energy_tick = 0U;
    tm->reproduction_attempts_tick = 0U;
    tm->reproduction_successes_tick = 0U;
    for (i = 0U; i < (size_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        tm->reproduction_failures_by_reason_tick[i] = 0U;
    }
}

void pal_run_summary_zero(pal_run_summary_t *rs) {
    size_t i;
    if (rs == NULL) {
        return;
    }
    rs->seed = UINT64_C(0);
    rs->ticks_requested = 0U;
    rs->ticks_executed = 0U;
    rs->extinct_at_tick = 0U;
    rs->has_extinct = 0U;
    rs->lineage_capacity_exhausted = 0U;
    rs->cohort_overflowed = 0U;
    rs->has_memory_budget = 0U;
    rs->has_execution_budget = 0U;
    rs->_pad0[0] = 0U;
    rs->_pad0[1] = 0U;
    rs->_pad0[2] = 0U;
    rs->lineage_exhausted_tick = 0U;
    rs->final_population = 0U;
    rs->peak_population = 0U;
    rs->total_births = 0U;
    rs->total_deaths = 0U;
    rs->total_mutations = 0U;
    rs->max_generation_reached = 0U;
    rs->max_lineage_depth = 0U;
    rs->lineage_nodes_recorded = 0U;
    rs->cumulative_virtual_execution_cost = UINT64_C(0);
    for (i = 0U; i < (size_t)PAL_NUM_OPCODES; ++i) {
        rs->cumulative_instruction_counts[i] = 0U;
        rs->cumulative_throttled_instruction_counts[i] = 0U;
        rs->cumulative_energy_rejected_instruction_counts[i] = 0U;
    }
    rs->total_resources_consumed = UINT64_C(0);
    rs->total_resources_replenished = UINT64_C(0);
    rs->memory_budget_bytes = 0U;
    rs->peak_memory_used_bytes = 0U;
    rs->final_memory_used_bytes = 0U;
    rs->total_memory_allocation_failures = 0U;
    rs->execution_budget_per_tick = 0U;
    rs->total_execution_budget_throttles = 0U;
    rs->total_instructions_attempted = 0U;
    rs->total_instructions_executed = 0U;
    rs->total_instructions_blocked_by_budget = 0U;
    rs->total_instructions_rejected_by_energy = 0U;
    rs->total_reproduction_attempts = 0U;
    for (i = 0U; i < (size_t)PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        rs->total_reproduction_failures_by_reason[i] = 0U;
    }
    rs->deceased_count_total = 0U;
    rs->deceased_age_sum_total = UINT64_C(0);
    rs->executing_organism_ticks_total = UINT64_C(0);
    rs->lifetime_virtual_cost_all_orgs = UINT64_C(0);
    rs->total_organisms_created = 0U;
    rs->max_cohort_generation = 0U;
    for (i = 0U; i < (size_t)PAL_MAX_GEN_COHORTS; ++i) {
        rs->cohorts[i].total_organisms = 0U;
        rs->cohorts[i].currently_living = 0U;
        rs->cohorts[i].deceased_count = 0U;
        rs->cohorts[i].total_reproductions = 0U;
        rs->cohorts[i].total_mutations = 0U;
        rs->cohorts[i]._pad = 0U;
        rs->cohorts[i].deceased_age_sum = UINT64_C(0);
    }
}

pal_status_t pal_metrics_compute_living_aggregates(
    const pal_organism_t *organisms,
    const pal_genome_t *genomes,
    const uint16_t *living_slots,
    uint32_t living_count,
    pal_tick_metrics_t *inout_tm
) {
    int32_t sorted_energies[PAL_MAX_POPULATION];
    uint16_t rep_gslots[PAL_MAX_POPULATION];
    uint16_t rep_counts[PAL_MAX_POPULATION];
    uint32_t unique_cnt = 0U;
    uint32_t i;

    if (inout_tm == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (living_count > 0U && (organisms == NULL || genomes == NULL || living_slots == NULL)) {
        return PAL_ERR_NULL_ARG;
    }
    if (living_count > PAL_MAX_POPULATION) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }

    inout_tm->population = living_count;
    inout_tm->energy_sum = 0;
    inout_tm->median_energy_x2 = 0;
    inout_tm->genome_length_min = 0U;
    inout_tm->genome_length_max = 0U;
    inout_tm->genome_length_sum = 0U;
    inout_tm->living_age_sum = UINT64_C(0);
    inout_tm->max_generation_living = 0U;
    inout_tm->unique_genomes = 0U;
    for (i = 0U; i <= (uint32_t)PAL_MAX_GENOME_LEN; ++i) {
        inout_tm->genome_length_distribution[i] = 0U;
    }
    for (i = 0U; i < (uint32_t)PAL_MAX_POPULATION; ++i) {
        inout_tm->unique_genome_counts[i] = 0U;
    }

    if (living_count == 0U) {
        return PAL_OK;
    }

    for (i = 0U; i < living_count; ++i) {
        uint16_t slot = living_slots[i];
        const pal_organism_t *org;
        const pal_genome_t *gen;
        uint16_t glen;
        uint32_t j;
        bool matched = false;
        int32_t key;
        uint32_t k;

        if (slot >= PAL_MAX_POPULATION) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        org = &organisms[slot];
        if (org->genome_slot >= PAL_MAX_POPULATION) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        gen = &genomes[org->genome_slot];
        glen = gen->length;
        if (glen < PAL_MIN_GENOME_LEN || glen > PAL_MAX_GENOME_LEN) {
            return PAL_ERR_GENOME_LENGTH;
        }

        inout_tm->energy_sum += (int64_t)org->energy;
        inout_tm->living_age_sum += (uint64_t)org->age;
        if (org->generation > inout_tm->max_generation_living) {
            inout_tm->max_generation_living = org->generation;
        }

        inout_tm->genome_length_sum += (uint32_t)glen;
        inout_tm->genome_length_distribution[glen] += 1U;
        if (i == 0U || glen < inout_tm->genome_length_min) {
            inout_tm->genome_length_min = glen;
        }
        if (i == 0U || glen > inout_tm->genome_length_max) {
            inout_tm->genome_length_max = glen;
        }

        /* Bounded insertion sort into sorted_energies */
        key = org->energy;
        k = i;
        while (k > 0U && sorted_energies[k - 1U] > key) {
            sorted_energies[k] = sorted_energies[k - 1U];
            --k;
        }
        sorted_energies[k] = key;

        for (j = 0U; j < unique_cnt; ++j) {
            if (pal_genome_equal(&genomes[rep_gslots[j]], gen)) {
                rep_counts[j] += 1U;
                matched = true;
                break;
            }
        }
        if (!matched) {
            rep_gslots[unique_cnt] = org->genome_slot;
            rep_counts[unique_cnt] = 1U;
            unique_cnt += 1U;
        }
    }

    if ((living_count & 1U) != 0U) {
        inout_tm->median_energy_x2 = sorted_energies[living_count / 2U] * 2;
    } else {
        inout_tm->median_energy_x2 =
            sorted_energies[(living_count / 2U) - 1U] + sorted_energies[living_count / 2U];
    }

    inout_tm->unique_genomes = unique_cnt;
    for (i = 0U; i < unique_cnt; ++i) {
        inout_tm->unique_genome_counts[i] = rep_counts[i];
    }
    return PAL_OK;
}
