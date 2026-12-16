#include "palimpsest/pal_lineage.h"

static pal_lineage_node_t *find_node_mut(pal_lineage_tracker_t *tracker, int32_t organism_id) {
    uint32_t i;
    if (tracker == NULL || organism_id <= PAL_INVALID_ORGANISM_ID) {
        return NULL;
    }
    /* Fast path when IDs are contiguous 1..count; bounded fallback otherwise. */
    if ((uint32_t)(organism_id - 1) < tracker->count &&
        tracker->nodes[(uint32_t)(organism_id - 1)].organism_id == organism_id) {
        return &tracker->nodes[(uint32_t)(organism_id - 1)];
    }
    for (i = 0U; i < tracker->count; ++i) {
        if (tracker->nodes[i].organism_id == organism_id) {
            return &tracker->nodes[i];
        }
    }
    return NULL;
}

void pal_lineage_init(pal_lineage_tracker_t *tracker) {
    if (tracker == NULL) {
        return;
    }
    tracker->count = 0U;
    tracker->max_depth = 0U;
}

pal_status_t pal_lineage_record_organism(
    pal_lineage_tracker_t *tracker,
    const pal_organism_t *org,
    uint16_t genome_length
) {
    pal_lineage_node_t *node;
    int32_t founder_id;

    if (tracker == NULL || org == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (org->organism_id <= PAL_INVALID_ORGANISM_ID || genome_length == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (find_node_mut(tracker, org->organism_id) != NULL) {
        return PAL_ERR_INVALID_ARG;
    }
    if (tracker->count >= PAL_MAX_LINEAGE_NODES) {
        return PAL_ERR_CAPACITY;
    }

    if (org->parent_id == PAL_NO_PARENT_ID) {
        founder_id = org->organism_id;
    } else {
        pal_lineage_node_t *parent = find_node_mut(tracker, org->parent_id);
        if (parent == NULL) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        founder_id = parent->founder_id;
        if (parent->first_child_id == PAL_INVALID_ORGANISM_ID) {
            parent->first_child_id = org->organism_id;
            parent->last_child_id = org->organism_id;
        } else {
            pal_lineage_node_t *prev_last = find_node_mut(tracker, parent->last_child_id);
            if (prev_last == NULL) {
                return PAL_ERR_OUT_OF_BOUNDS;
            }
            prev_last->next_sibling_id = org->organism_id;
            parent->last_child_id = org->organism_id;
        }
    }

    node = &tracker->nodes[tracker->count];
    node->organism_id = org->organism_id;
    node->parent_id = org->parent_id;
    node->founder_id = founder_id;
    node->first_child_id = PAL_INVALID_ORGANISM_ID;
    node->last_child_id = PAL_INVALID_ORGANISM_ID;
    node->next_sibling_id = PAL_INVALID_ORGANISM_ID;
    node->generation = org->generation;
    node->birth_tick = org->birth_tick;
    node->death_tick = 0U;
    node->initial_genome_length = genome_length;
    node->inherited_mutation_count = org->inherited_mutation_count;
    node->alive = org->alive;
    node->death_cause = org->death_cause;
    node->_pad[0] = 0U;
    node->_pad[1] = 0U;

    tracker->count += 1U;
    if (org->generation > tracker->max_depth) {
        tracker->max_depth = org->generation;
    }
    return PAL_OK;
}

pal_status_t pal_lineage_record_death(
    pal_lineage_tracker_t *tracker,
    const pal_organism_t *org
) {
    pal_lineage_node_t *node;

    if (tracker == NULL || org == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (org->alive != 0U) {
        return PAL_OK;
    }
    node = find_node_mut(tracker, org->organism_id);
    if (node == NULL) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    node->alive = 0U;
    node->death_tick = org->death_tick;
    node->death_cause = org->death_cause;
    return PAL_OK;
}

const pal_lineage_node_t *pal_lineage_find_node(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id
) {
    uint32_t i;
    if (tracker == NULL || organism_id <= PAL_INVALID_ORGANISM_ID) {
        return NULL;
    }
    if ((uint32_t)(organism_id - 1) < tracker->count &&
        tracker->nodes[(uint32_t)(organism_id - 1)].organism_id == organism_id) {
        return &tracker->nodes[(uint32_t)(organism_id - 1)];
    }
    for (i = 0U; i < tracker->count; ++i) {
        if (tracker->nodes[i].organism_id == organism_id) {
            return &tracker->nodes[i];
        }
    }
    return NULL;
}

pal_status_t pal_lineage_get_children(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id,
    int32_t *out_ids,
    size_t max_out,
    size_t *out_count
) {
    const pal_lineage_node_t *node;
    int32_t cur_id;
    size_t n = 0U;
    size_t guard = 0U;

    if (tracker == NULL || out_ids == NULL || out_count == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    node = pal_lineage_find_node(tracker, organism_id);
    if (node == NULL) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }

    cur_id = node->first_child_id;
    while (cur_id != PAL_INVALID_ORGANISM_ID && guard < (size_t)tracker->count) {
        const pal_lineage_node_t *child;
        if (n >= max_out) {
            return PAL_ERR_CAPACITY;
        }
        out_ids[n] = cur_id;
        n += 1U;
        child = pal_lineage_find_node(tracker, cur_id);
        if (child == NULL) {
            break;
        }
        cur_id = child->next_sibling_id;
        guard += 1U;
    }
    *out_count = n;
    return PAL_OK;
}

pal_status_t pal_lineage_get_ancestors(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id,
    int32_t *out_ids,
    size_t max_out,
    size_t *out_count
) {
    const pal_lineage_node_t *node;
    int32_t cur_id;
    size_t n = 0U;
    size_t guard = 0U;

    if (tracker == NULL || out_ids == NULL || out_count == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    node = pal_lineage_find_node(tracker, organism_id);
    if (node == NULL) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }

    cur_id = node->parent_id;
    while (cur_id != PAL_NO_PARENT_ID && guard < (size_t)tracker->count) {
        const pal_lineage_node_t *anc;
        if (n >= max_out) {
            return PAL_ERR_CAPACITY;
        }
        out_ids[n] = cur_id;
        n += 1U;
        anc = pal_lineage_find_node(tracker, cur_id);
        if (anc == NULL) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        cur_id = anc->parent_id;
        guard += 1U;
    }
    *out_count = n;
    return PAL_OK;
}

uint32_t pal_lineage_max_depth(const pal_lineage_tracker_t *tracker) {
    if (tracker == NULL) {
        return 0U;
    }
    return tracker->max_depth;
}
