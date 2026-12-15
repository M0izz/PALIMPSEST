#ifndef PALIMPSEST_PAL_MEMORY_H
#define PALIMPSEST_PAL_MEMORY_H

#include "pal_limits.h"
#include "pal_types.h"

/*
 * Part 1: Physical C99 Fixed-Capacity Memory Arena Primitives (heap-free).
 * Explicitly separate from Part 2 (M1.2 experimental modeled byte weights).
 */

typedef struct {
    uint8_t *backing;
    uint8_t *in_use;
    uint32_t capacity;
    uint32_t stride_bytes;
    uint32_t used_count;
    uint32_t peak_count;
    uint32_t alloc_failures;
} pal_slot_arena_t;

pal_status_t pal_slot_arena_init(
    pal_slot_arena_t *arena,
    void *backing,
    uint8_t *in_use_flags,
    uint32_t capacity,
    uint32_t stride_bytes
);

pal_status_t pal_slot_arena_alloc(
    pal_slot_arena_t *arena,
    uint32_t *out_slot,
    void **out_ptr
);

pal_status_t pal_slot_arena_free(pal_slot_arena_t *arena, uint32_t slot);
pal_status_t pal_slot_arena_get(const pal_slot_arena_t *arena, uint32_t slot, void **out_ptr);

typedef struct {
    uint8_t *backing;
    size_t   capacity_bytes;
    size_t   offset_bytes;
    size_t   peak_bytes;
    uint32_t alloc_failures;
} pal_bump_arena_t;

pal_status_t pal_bump_arena_init(pal_bump_arena_t *arena, void *backing, size_t capacity_bytes);
pal_status_t pal_bump_arena_alloc(
    pal_bump_arena_t *arena,
    size_t size_bytes,
    size_t align_bytes,
    void **out_ptr
);
void pal_bump_arena_reset(pal_bump_arena_t *arena);

/*
 * Part 2: M1.2 Modeled Byte-Budget Accountant.
 * Tracks hypothetical model weights (runtime + 64B/org + 4B/inst + 24B/lineage)
 * independently of actual C sizeof() arena footprint.
 */

typedef struct {
    uint32_t total_budget_bytes;
    uint32_t organism_struct_bytes;
    uint32_t instruction_bytes;
    uint32_t lineage_node_bytes;
    uint32_t runtime_overhead_bytes;
    uint32_t device_sram_ref_bytes;
    uint8_t  has_budget_limit;
    uint8_t  _pad[3];
} pal_mem_budget_config_t;

typedef struct {
    uint32_t runtime_bytes;
    uint32_t organism_metadata_bytes;
    uint32_t genome_bytes;
    uint32_t lineage_bytes;
    uint32_t total_used_bytes;
    uint32_t budget_bytes;
    uint32_t allocation_failures;
    uint8_t  has_budget_limit;
    uint8_t  _pad[3];
} pal_mem_snapshot_t;

typedef struct {
    pal_mem_budget_config_t config;
    uint32_t                allocation_failures;
} pal_mem_accountant_t;

pal_status_t pal_mem_budget_config_default(pal_mem_budget_config_t *cfg, bool bounded, uint32_t budget_bytes);
pal_status_t pal_mem_accountant_init(pal_mem_accountant_t *acct, const pal_mem_budget_config_t *cfg);
pal_status_t pal_mem_accountant_snapshot(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    pal_mem_snapshot_t *out_snap
);
pal_status_t pal_mem_accountant_can_allocate_child(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    uint32_t child_genome_len,
    bool *out_allowed
);
pal_status_t pal_mem_accountant_can_grow_genome(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    uint32_t extra_instructions,
    bool *out_allowed
);
void pal_mem_accountant_record_failure(pal_mem_accountant_t *acct);

#endif /* PALIMPSEST_PAL_MEMORY_H */
