#include "palimpsest/pal_organism.h"

static pal_status_t init_organism_common(
    pal_organism_t *org,
    int32_t organism_id,
    int32_t parent_id,
    uint16_t genome_slot,
    int32_t initial_energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y,
    uint32_t generation,
    uint32_t birth_tick,
    uint16_t inherited_mutation_count
) {
    if (org == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (organism_id <= PAL_INVALID_ORGANISM_ID ||
        genome_slot == PAL_INVALID_SLOT ||
        initial_energy < 1 ||
        max_energy < initial_energy ||
        max_energy > PAL_MAX_ENERGY_VAL ||
        max_lifespan < 1U) {
        return PAL_ERR_INVALID_ARG;
    }

    org->organism_id = organism_id;
    org->parent_id = parent_id;
    org->energy = initial_energy;
    org->max_energy = max_energy;
    org->stored_resources = 0;
    org->r_sense = 0;
    org->age = 0U;
    org->max_lifespan = max_lifespan;
    org->birth_tick = birth_tick;
    org->death_tick = 0U;
    org->execution_count = 0U;
    org->virtual_cost_total = 0U;
    org->generation = generation;
    org->reproduction_count = 0U;
    org->reproduction_attempts = 0U;
    org->reproduction_failures = 0U;
    org->mutation_count = (uint32_t)inherited_mutation_count;
    org->inherited_mutation_count = inherited_mutation_count;
    org->grid_x = x;
    org->grid_y = y;
    org->pc = 0U;
    org->genome_slot = genome_slot;
    org->alive = 1U;
    org->permanently_halted = 0U;
    org->reproduced_this_tick = 0U;
    org->death_cause = (uint8_t)PAL_DEATH_NONE;
    org->_pad[0] = 0U;
    org->_pad[1] = 0U;
    return PAL_OK;
}

pal_status_t pal_organism_init_founder(
    pal_organism_t *org,
    int32_t organism_id,
    uint16_t genome_slot,
    int32_t initial_energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y
) {
    return init_organism_common(
        org,
        organism_id,
        PAL_NO_PARENT_ID,
        genome_slot,
        initial_energy,
        max_energy,
        max_lifespan,
        x,
        y,
        0U,
        0U,
        0U
    );
}

pal_status_t pal_organism_init_child(
    pal_organism_t *org,
    int32_t organism_id,
    int32_t parent_id,
    uint16_t genome_slot,
    int32_t initial_energy,
    int32_t max_energy,
    uint32_t max_lifespan,
    uint16_t x,
    uint16_t y,
    uint32_t generation,
    uint32_t birth_tick,
    uint16_t inherited_mutation_count
) {
    if (parent_id <= PAL_INVALID_ORGANISM_ID || generation == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    return init_organism_common(
        org,
        organism_id,
        parent_id,
        genome_slot,
        initial_energy,
        max_energy,
        max_lifespan,
        x,
        y,
        generation,
        birth_tick,
        inherited_mutation_count
    );
}

pal_status_t pal_organism_validate(const pal_organism_t *org) {
    if (org == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (org->organism_id <= PAL_INVALID_ORGANISM_ID) {
        return PAL_ERR_INVALID_ARG;
    }
    if (org->max_energy < 1 || org->max_energy > PAL_MAX_ENERGY_VAL) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (org->energy < 0 || org->energy > org->max_energy) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (org->max_lifespan < 1U || org->genome_slot == PAL_INVALID_SLOT) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

bool pal_organism_is_founder(const pal_organism_t *org) {
    if (org == NULL) {
        return false;
    }
    return org->parent_id == PAL_NO_PARENT_ID;
}
