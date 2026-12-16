#include "palimpsest/pal_env.h"

void pal_env_config_default(pal_env_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg->width = 8U;
    cfg->height = 8U;
    cfg->cell_capacity = 3U;
    cfg->max_population = 64U;
    cfg->initial_cell_resources = 12;
    cfg->initial_resource_jitter = 4;
    cfg->max_cell_resources = 24;
    cfg->replenish_rate = 2;
    cfg->max_gather_per_op = 6;
    cfg->max_cargo_resources = 24;
    cfg->energy_per_resource = 3;
    cfg->toroidal = 0U;
    cfg->_pad[0] = 0U;
    cfg->_pad[1] = 0U;
    cfg->_pad[2] = 0U;
}

pal_status_t pal_env_config_validate(const pal_env_config_t *cfg) {
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (cfg->width < 1U || cfg->height < 1U ||
        cfg->width > PAL_MAX_GRID_W || cfg->height > PAL_MAX_GRID_H) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (cfg->initial_cell_resources < 0 || cfg->max_cell_resources < 0 ||
        cfg->initial_cell_resources > cfg->max_cell_resources ||
        cfg->initial_resource_jitter < 0 || cfg->replenish_rate < 0) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->cell_capacity < 1U || cfg->cell_capacity > PAL_MAX_CELL_CAPACITY) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->max_population < 1U || cfg->max_population > PAL_MAX_POPULATION) {
        return PAL_ERR_INVALID_ARG;
    }
    if (cfg->max_gather_per_op < 1 || cfg->max_cargo_resources < 1 || cfg->energy_per_resource < 1) {
        return PAL_ERR_INVALID_ARG;
    }
    return PAL_OK;
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

pal_status_t pal_env_init(pal_environment_t *env, const pal_env_config_t *cfg, pal_prng_t *rng) {
    pal_status_t st;
    uint16_t y;
    uint16_t x;
    size_t i;

    if (env == NULL || cfg == NULL || rng == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_env_config_validate(cfg);
    if (st != PAL_OK) {
        return st;
    }

    env->config = *cfg;
    env->total_resources_consumed = UINT64_C(0);
    env->total_resources_replenished = UINT64_C(0);

    for (i = 0U; i < (size_t)PAL_MAX_GRID_CELLS; ++i) {
        size_t k;
        env->cells[i].resources = 0;
        env->cells[i].occupant_count = 0U;
        env->cells[i]._pad[0] = 0U;
        env->cells[i]._pad[1] = 0U;
        env->cells[i]._pad[2] = 0U;
        for (k = 0U; k < (size_t)PAL_MAX_CELL_CAPACITY; ++k) {
            env->cells[i].occupant_ids[k] = PAL_INVALID_ORGANISM_ID;
            env->cells[i].occupant_slots[k] = PAL_INVALID_SLOT;
        }
    }

    /* Row-major initialization (y outer, x inner) matching Python Environment.__init__. */
    for (y = 0U; y < cfg->height; ++y) {
        for (x = 0U; x < cfg->width; ++x) {
            int32_t jitter = 0;
            int32_t amt;
            size_t idx = (size_t)y * (size_t)cfg->width + (size_t)x;
            if (cfg->initial_resource_jitter > 0) {
                st = pal_prng_range_i32(rng, -cfg->initial_resource_jitter, cfg->initial_resource_jitter, &jitter);
                if (st != PAL_OK) {
                    return st;
                }
            }
            amt = clamp_i32(cfg->initial_cell_resources + jitter, 0, cfg->max_cell_resources);
            env->cells[idx].resources = amt;
        }
    }
    return PAL_OK;
}

bool pal_env_in_bounds(const pal_environment_t *env, int32_t x, int32_t y) {
    if (env == NULL) {
        return false;
    }
    return (x >= 0 && y >= 0 && x < (int32_t)env->config.width && y < (int32_t)env->config.height);
}

pal_status_t pal_env_resolve_coords(
    const pal_environment_t *env,
    int32_t x,
    int32_t y,
    uint16_t *out_x,
    uint16_t *out_y,
    bool *out_valid
) {
    if (env == NULL || out_x == NULL || out_y == NULL || out_valid == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (env->config.toroidal != 0U) {
        int32_t w = (int32_t)env->config.width;
        int32_t h = (int32_t)env->config.height;
        int32_t rx = ((x % w) + w) % w;
        int32_t ry = ((y % h) + h) % h;
        *out_x = (uint16_t)rx;
        *out_y = (uint16_t)ry;
        *out_valid = true;
        return PAL_OK;
    }
    if (pal_env_in_bounds(env, x, y)) {
        *out_x = (uint16_t)x;
        *out_y = (uint16_t)y;
        *out_valid = true;
        return PAL_OK;
    }
    *out_valid = false;
    return PAL_OK;
}

const pal_cell_t *pal_env_cell_at_const(const pal_environment_t *env, uint16_t x, uint16_t y) {
    if (env == NULL || x >= env->config.width || y >= env->config.height) {
        return NULL;
    }
    return &env->cells[(size_t)y * (size_t)env->config.width + (size_t)x];
}

pal_cell_t *pal_env_cell_at(pal_environment_t *env, uint16_t x, uint16_t y) {
    if (env == NULL || x >= env->config.width || y >= env->config.height) {
        return NULL;
    }
    return &env->cells[(size_t)y * (size_t)env->config.width + (size_t)x];
}

bool pal_env_can_place(const pal_environment_t *env, int32_t x, int32_t y) {
    const pal_cell_t *cell;
    if (!pal_env_in_bounds(env, x, y)) {
        return false;
    }
    cell = pal_env_cell_at_const(env, (uint16_t)x, (uint16_t)y);
    return (cell != NULL) && ((uint16_t)cell->occupant_count < env->config.cell_capacity);
}

pal_status_t pal_env_add_occupant(
    pal_environment_t *env,
    int32_t organism_id,
    uint16_t slot,
    uint16_t x,
    uint16_t y
) {
    pal_cell_t *cell;
    if (env == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (organism_id == PAL_INVALID_ORGANISM_ID) {
        return PAL_ERR_INVALID_ARG;
    }
    if (!pal_env_can_place(env, (int32_t)x, (int32_t)y)) {
        return PAL_ERR_CAPACITY;
    }
    cell = pal_env_cell_at(env, x, y);
    cell->occupant_ids[cell->occupant_count] = organism_id;
    cell->occupant_slots[cell->occupant_count] = slot;
    cell->occupant_count += 1U;
    return PAL_OK;
}

pal_status_t pal_env_remove_occupant(pal_environment_t *env, int32_t organism_id, uint16_t x, uint16_t y) {
    pal_cell_t *cell;
    uint8_t i;

    if (env == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (!pal_env_in_bounds(env, (int32_t)x, (int32_t)y)) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    cell = pal_env_cell_at(env, x, y);
    for (i = 0U; i < cell->occupant_count; ++i) {
        if (cell->occupant_ids[i] == organism_id) {
            uint8_t j;
            for (j = i; (uint8_t)(j + 1U) < cell->occupant_count; ++j) {
                cell->occupant_ids[j] = cell->occupant_ids[j + 1U];
                cell->occupant_slots[j] = cell->occupant_slots[j + 1U];
            }
            cell->occupant_count -= 1U;
            cell->occupant_ids[cell->occupant_count] = PAL_INVALID_ORGANISM_ID;
            cell->occupant_slots[cell->occupant_count] = PAL_INVALID_SLOT;
            return PAL_OK;
        }
    }
    return PAL_ERR_OUT_OF_BOUNDS;
}

uint64_t pal_env_total_resources(const pal_environment_t *env) {
    uint64_t total = UINT64_C(0);
    size_t count;
    size_t i;

    if (env == NULL) {
        return UINT64_C(0);
    }
    count = (size_t)env->config.width * (size_t)env->config.height;
    for (i = 0U; i < count; ++i) {
        total += (uint64_t)(uint32_t)env->cells[i].resources;
    }
    return total;
}

uint32_t pal_env_total_occupants(const pal_environment_t *env) {
    uint32_t total = 0U;
    size_t count;
    size_t i;

    if (env == NULL) {
        return 0U;
    }
    count = (size_t)env->config.width * (size_t)env->config.height;
    for (i = 0U; i < count; ++i) {
        total += (uint32_t)env->cells[i].occupant_count;
    }
    return total;
}

pal_status_t pal_env_collect_open_cells(
    const pal_environment_t *env,
    pal_coord_t *out_coords,
    size_t max_coords,
    size_t *out_count
) {
    size_t n = 0U;
    uint16_t y;
    uint16_t x;

    if (env == NULL || out_coords == NULL || out_count == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    for (y = 0U; y < env->config.height; ++y) {
        for (x = 0U; x < env->config.width; ++x) {
            if (pal_env_can_place(env, (int32_t)x, (int32_t)y)) {
                if (n >= max_coords) {
                    return PAL_ERR_CAPACITY;
                }
                out_coords[n].x = x;
                out_coords[n].y = y;
                n += 1U;
            }
        }
    }
    *out_count = n;
    return PAL_OK;
}

static const int32_t g_dir_dx[4] = { 0, 1, 0, -1 };
static const int32_t g_dir_dy[4] = { -1, 0, 1, 0 };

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
) {
    int32_t nx;
    int32_t ny;
    uint16_t tx = 0U;
    uint16_t ty = 0U;
    bool valid = false;
    pal_status_t st;

    if (env == NULL || out_x == NULL || out_y == NULL || out_moved == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (!pal_env_in_bounds(env, (int32_t)from_x, (int32_t)from_y)) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }

    *out_x = from_x;
    *out_y = from_y;
    *out_moved = false;

    if (direction < 0 || direction >= 4) {
        return PAL_OK;
    }

    nx = (int32_t)from_x + g_dir_dx[direction];
    ny = (int32_t)from_y + g_dir_dy[direction];
    st = pal_env_resolve_coords(env, nx, ny, &tx, &ty, &valid);
    if (st != PAL_OK) {
        return st;
    }
    if (!valid || (tx == from_x && ty == from_y)) {
        return PAL_OK;
    }
    if (!pal_env_can_place(env, (int32_t)tx, (int32_t)ty)) {
        return PAL_OK;
    }

    (void)pal_env_remove_occupant(env, organism_id, from_x, from_y);
    st = pal_env_add_occupant(env, organism_id, slot, tx, ty);
    if (st != PAL_OK) {
        return st;
    }
    *out_x = tx;
    *out_y = ty;
    *out_moved = true;
    return PAL_OK;
}

pal_status_t pal_env_best_neighbor_direction(
    const pal_environment_t *env,
    uint16_t x,
    uint16_t y,
    int32_t *out_dir
) {
    const pal_cell_t *cur;
    int32_t best_res;
    int32_t best_dir = 4;
    int32_t d;

    if (env == NULL || out_dir == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    cur = pal_env_cell_at_const(env, x, y);
    if (cur == NULL) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    best_res = cur->resources;

    for (d = 0; d < 4; ++d) {
        uint16_t tx = 0U;
        uint16_t ty = 0U;
        bool valid = false;
        const pal_cell_t *nbr;
        pal_status_t st = pal_env_resolve_coords(
            env, (int32_t)x + g_dir_dx[d], (int32_t)y + g_dir_dy[d], &tx, &ty, &valid
        );
        if (st != PAL_OK) {
            return st;
        }
        if (!valid) {
            continue;
        }
        nbr = pal_env_cell_at_const(env, tx, ty);
        if (nbr != NULL && nbr->resources > best_res) {
            best_res = nbr->resources;
            best_dir = d;
        }
    }

    *out_dir = best_dir;
    return PAL_OK;
}

pal_status_t pal_env_harvest(
    pal_environment_t *env,
    uint16_t x,
    uint16_t y,
    int32_t requested,
    int32_t *out_taken
) {
    pal_cell_t *cell;
    int32_t taken;
    uint64_t next_consumed = UINT64_C(0);

    if (env == NULL || out_taken == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (!pal_env_in_bounds(env, (int32_t)x, (int32_t)y)) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (requested <= 0) {
        *out_taken = 0;
        return PAL_OK;
    }
    cell = pal_env_cell_at(env, x, y);
    if (cell->resources <= 0) {
        *out_taken = 0;
        return PAL_OK;
    }
    taken = (requested < cell->resources) ? requested : cell->resources;
    if (!pal_u64_add_checked(env->total_resources_consumed, (uint64_t)(uint32_t)taken, &next_consumed)) {
        return PAL_ERR_OVERFLOW;
    }
    cell->resources -= taken;
    env->total_resources_consumed = next_consumed;
    *out_taken = taken;
    return PAL_OK;
}

bool pal_env_find_reproduction_cell(
    const pal_environment_t *env,
    uint16_t parent_x,
    uint16_t parent_y,
    bool prefer_adjacent,
    uint16_t *out_x,
    uint16_t *out_y
) {
    int32_t d;

    if (env == NULL || out_x == NULL || out_y == NULL) {
        return false;
    }
    if (!pal_env_in_bounds(env, (int32_t)parent_x, (int32_t)parent_y)) {
        return false;
    }

    if (!prefer_adjacent && pal_env_can_place(env, (int32_t)parent_x, (int32_t)parent_y)) {
        *out_x = parent_x;
        *out_y = parent_y;
        return true;
    }

    for (d = 0; d < 4; ++d) {
        uint16_t tx = 0U;
        uint16_t ty = 0U;
        bool valid = false;
        pal_status_t st = pal_env_resolve_coords(
            env,
            (int32_t)parent_x + g_dir_dx[d],
            (int32_t)parent_y + g_dir_dy[d],
            &tx,
            &ty,
            &valid
        );
        if (st == PAL_OK && valid && !(tx == parent_x && ty == parent_y) &&
            pal_env_can_place(env, (int32_t)tx, (int32_t)ty)) {
            *out_x = tx;
            *out_y = ty;
            return true;
        }
    }

    if (prefer_adjacent && pal_env_can_place(env, (int32_t)parent_x, (int32_t)parent_y)) {
        *out_x = parent_x;
        *out_y = parent_y;
        return true;
    }

    return false;
}

pal_status_t pal_env_replenish(pal_environment_t *env, int32_t *out_added) {
    int32_t rate;
    int32_t cap;
    int32_t added_this_tick = 0;
    uint16_t y;
    uint16_t x;
    uint64_t next_total = UINT64_C(0);
    pal_status_t st;

    if (env == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_env_config_validate(&env->config);
    if (st != PAL_OK) {
        return st;
    }

    rate = env->config.replenish_rate;
    cap = env->config.max_cell_resources;
    if (rate == 0) {
        if (out_added != NULL) {
            *out_added = 0;
        }
        return PAL_OK;
    }

    for (y = 0U; y < env->config.height; ++y) {
        for (x = 0U; x < env->config.width; ++x) {
            pal_cell_t *cell = pal_env_cell_at(env, x, y);
            if (cell != NULL && cell->resources < cap) {
                int32_t avail = cap - cell->resources;
                int32_t delta = (rate < avail) ? rate : avail;
                if (added_this_tick > (INT32_MAX - delta)) {
                    return PAL_ERR_OVERFLOW;
                }
                cell->resources += delta;
                added_this_tick += delta;
            }
        }
    }

    if (!pal_u64_add_checked(
            env->total_resources_replenished,
            (uint64_t)(uint32_t)added_this_tick,
            &next_total
        )) {
        return PAL_ERR_OVERFLOW;
    }
    env->total_resources_replenished = next_total;
    if (out_added != NULL) {
        *out_added = added_this_tick;
    }
    return PAL_OK;
}
