#ifndef PALIMPSEST_PAL_ENV_H
#define PALIMPSEST_PAL_ENV_H

#include "pal_limits.h"
#include "pal_prng.h"
#include "pal_types.h"

/*
 * Bounded 2D spatial environment matching src/palimpsest/environment.py.
 * Row-major indexing: index = y * width + x. Direction encoding 0..3 = N,E,S,W.
 */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t cell_capacity;
    uint16_t max_population;
    int32_t  initial_cell_resources;
    int32_t  initial_resource_jitter;
    int32_t  max_cell_resources;
    int32_t  replenish_rate;
    int32_t  max_gather_per_op;
    int32_t  max_cargo_resources;
    int32_t  energy_per_resource;
    uint8_t  toroidal;
    uint8_t  _pad[3];
} pal_env_config_t;

typedef struct {
    int32_t  resources;
    int32_t  occupant_ids[PAL_MAX_CELL_CAPACITY];
    uint16_t occupant_slots[PAL_MAX_CELL_CAPACITY];
    uint8_t  occupant_count;
    uint8_t  _pad[3];
} pal_cell_t;

typedef struct {
    pal_env_config_t config;
    pal_cell_t       cells[PAL_MAX_GRID_CELLS];
    uint64_t         total_resources_consumed;
    uint64_t         total_resources_replenished;
} pal_environment_t;

typedef struct {
    uint16_t x;
    uint16_t y;
} pal_coord_t;

void pal_env_config_default(pal_env_config_t *cfg);
pal_status_t pal_env_config_validate(const pal_env_config_t *cfg);
pal_status_t pal_env_init(pal_environment_t *env, const pal_env_config_t *cfg, pal_prng_t *rng);

bool pal_env_in_bounds(const pal_environment_t *env, int32_t x, int32_t y);
pal_status_t pal_env_resolve_coords(const pal_environment_t *env, int32_t x, int32_t y, uint16_t *out_x, uint16_t *out_y, bool *out_valid);

const pal_cell_t *pal_env_cell_at_const(const pal_environment_t *env, uint16_t x, uint16_t y);
pal_cell_t *pal_env_cell_at(pal_environment_t *env, uint16_t x, uint16_t y);

bool pal_env_can_place(const pal_environment_t *env, int32_t x, int32_t y);
pal_status_t pal_env_add_occupant(pal_environment_t *env, int32_t organism_id, uint16_t slot, uint16_t x, uint16_t y);
pal_status_t pal_env_remove_occupant(pal_environment_t *env, int32_t organism_id, uint16_t x, uint16_t y);

pal_status_t pal_env_move_occupant(
    pal_environment_t *env,
    int32_t organism_id,
    uint16_t slot,
    uint16_t from_x,
    uint16_t from_y,
    int32_t direction,
    uint16_t *out_x,
    uint16_t *out_y,
    bool *out_moved
);

/* Return 0..3 for strictly richest adjacent cell, or 4 if current cell >= all valid neighbors. */
pal_status_t pal_env_best_neighbor_direction(
    const pal_environment_t *env,
    uint16_t x,
    uint16_t y,
    int32_t *out_dir
);

/* Remove up to `requested` resources from cell (x, y) and accumulate consumed total safely. */
pal_status_t pal_env_harvest(
    pal_environment_t *env,
    uint16_t x,
    uint16_t y,
    int32_t requested,
    int32_t *out_taken
);

uint64_t pal_env_total_resources(const pal_environment_t *env);
uint32_t pal_env_total_occupants(const pal_environment_t *env);

/* Collect all row-major open coordinates (y outer, x inner) up to PAL_MAX_GRID_CELLS. */
pal_status_t pal_env_collect_open_cells(
    const pal_environment_t *env,
    pal_coord_t *out_coords,
    size_t max_coords,
    size_t *out_count
);

/*
 * Find placement cell for offspring matching Python Environment.find_reproduction_cell:
 *   - prefer_adjacent != 0: scan N/E/S/W neighbors (excluding self), then parent cell.
 *   - prefer_adjacent == 0: scan parent cell first, then N/E/S/W neighbors (excluding self).
 * Consumes 0 PRNG draws.
 */
bool pal_env_find_reproduction_cell(
    const pal_environment_t *env,
    uint16_t parent_x,
    uint16_t parent_y,
    bool prefer_adjacent,
    uint16_t *out_x,
    uint16_t *out_y
);

/* Row-major replenish matching Python Environment.replenish (0 PRNG draws). */
pal_status_t pal_env_replenish(pal_environment_t *env, int32_t *out_added);

#endif /* PALIMPSEST_PAL_ENV_H */
