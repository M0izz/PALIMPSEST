#ifndef PALIMPSEST_PAL_LINEAGE_H
#define PALIMPSEST_PAL_LINEAGE_H

#include "pal_limits.h"
#include "pal_organism.h"
#include "pal_types.h"

/*
 * Bounded genealogy forest matching src/palimpsest/lineage.py using intrusive sibling links
 * (0 = null sentinel, valid organism IDs >= 1) without recursion or dynamic allocation.
 */
typedef struct {
    int32_t  organism_id;
    int32_t  parent_id;
    int32_t  founder_id;
    int32_t  first_child_id;
    int32_t  last_child_id;
    int32_t  next_sibling_id;
    uint32_t generation;
    uint32_t birth_tick;
    uint32_t death_tick;
    uint16_t initial_genome_length;
    uint16_t inherited_mutation_count;
    uint8_t  alive;
    uint8_t  death_cause;
    uint8_t  _pad[2];
} pal_lineage_node_t;

typedef struct {
    pal_lineage_node_t nodes[PAL_MAX_LINEAGE_NODES];
    uint32_t           count;
    uint32_t           max_depth;
} pal_lineage_tracker_t;

void pal_lineage_init(pal_lineage_tracker_t *tracker);

pal_status_t pal_lineage_record_organism(
    pal_lineage_tracker_t *tracker,
    const pal_organism_t *org,
    uint16_t genome_length
);

pal_status_t pal_lineage_record_death(
    pal_lineage_tracker_t *tracker,
    const pal_organism_t *org
);

const pal_lineage_node_t *pal_lineage_find_node(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id
);

pal_status_t pal_lineage_get_children(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id,
    int32_t *out_ids,
    size_t max_out,
    size_t *out_count
);

pal_status_t pal_lineage_get_ancestors(
    const pal_lineage_tracker_t *tracker,
    int32_t organism_id,
    int32_t *out_ids,
    size_t max_out,
    size_t *out_count
);

uint32_t pal_lineage_max_depth(const pal_lineage_tracker_t *tracker);

#endif /* PALIMPSEST_PAL_LINEAGE_H */
