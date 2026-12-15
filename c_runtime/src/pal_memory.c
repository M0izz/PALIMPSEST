#include "palimpsest/pal_memory.h"

pal_status_t pal_slot_arena_init(
    pal_slot_arena_t *arena,
    void *backing,
    uint8_t *in_use_flags,
    uint32_t capacity,
    uint32_t stride_bytes
) {
    uint32_t total;
    uint32_t i;

    if (arena == NULL || backing == NULL || in_use_flags == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (capacity == 0U || stride_bytes == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    if (!pal_u32_mul_checked(capacity, stride_bytes, &total)) {
        return PAL_ERR_OVERFLOW;
    }

    arena->backing = (uint8_t *)backing;
    arena->in_use = in_use_flags;
    arena->capacity = capacity;
    arena->stride_bytes = stride_bytes;
    arena->used_count = 0U;
    arena->peak_count = 0U;
    arena->alloc_failures = 0U;

    for (i = 0U; i < capacity; ++i) {
        arena->in_use[i] = 0U;
    }
    for (i = 0U; i < total; ++i) {
        arena->backing[i] = 0U;
    }
    return PAL_OK;
}

pal_status_t pal_slot_arena_alloc(
    pal_slot_arena_t *arena,
    uint32_t *out_slot,
    void **out_ptr
) {
    uint32_t i;

    if (arena == NULL || out_slot == NULL || out_ptr == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (arena->backing == NULL || arena->in_use == NULL || arena->capacity == 0U || arena->stride_bytes == 0U) {
        return PAL_ERR_INVALID_ARG;
    }

    for (i = 0U; i < arena->capacity; ++i) {
        if (arena->in_use[i] == 0U) {
            uint32_t base = i * arena->stride_bytes;
            uint32_t b;
            arena->in_use[i] = 1U;
            arena->used_count += 1U;
            if (arena->used_count > arena->peak_count) {
                arena->peak_count = arena->used_count;
            }
            for (b = 0U; b < arena->stride_bytes; ++b) {
                arena->backing[base + b] = 0U;
            }
            *out_slot = i;
            *out_ptr = (void *)&arena->backing[base];
            return PAL_OK;
        }
    }

    arena->alloc_failures += 1U;
    return PAL_ERR_CAPACITY;
}

pal_status_t pal_slot_arena_free(pal_slot_arena_t *arena, uint32_t slot) {
    if (arena == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (slot >= arena->capacity) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (arena->in_use[slot] == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    arena->in_use[slot] = 0U;
    if (arena->used_count > 0U) {
        arena->used_count -= 1U;
    }
    return PAL_OK;
}

pal_status_t pal_slot_arena_get(const pal_slot_arena_t *arena, uint32_t slot, void **out_ptr) {
    if (arena == NULL || out_ptr == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (slot >= arena->capacity) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (arena->in_use[slot] == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    *out_ptr = (void *)&arena->backing[slot * arena->stride_bytes];
    return PAL_OK;
}

pal_status_t pal_bump_arena_init(pal_bump_arena_t *arena, void *backing, size_t capacity_bytes) {
    size_t i;

    if (arena == NULL || backing == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (capacity_bytes == 0U) {
        return PAL_ERR_INVALID_ARG;
    }

    arena->backing = (uint8_t *)backing;
    arena->capacity_bytes = capacity_bytes;
    arena->offset_bytes = 0U;
    arena->peak_bytes = 0U;
    arena->alloc_failures = 0U;
    for (i = 0U; i < capacity_bytes; ++i) {
        arena->backing[i] = 0U;
    }
    return PAL_OK;
}

pal_status_t pal_bump_arena_alloc(
    pal_bump_arena_t *arena,
    size_t size_bytes,
    size_t align_bytes,
    void **out_ptr
) {
    uintptr_t base_addr;
    uintptr_t cur_addr;
    uintptr_t aligned_addr;
    size_t pad;
    size_t start_off;

    if (arena == NULL || out_ptr == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (arena->backing == NULL || size_bytes == 0U || align_bytes == 0U || (align_bytes & (align_bytes - 1U)) != 0U) {
        return PAL_ERR_INVALID_ARG;
    }

    base_addr = (uintptr_t)arena->backing;
    cur_addr = base_addr + (uintptr_t)arena->offset_bytes;
    aligned_addr = (cur_addr + (uintptr_t)(align_bytes - 1U)) & ~((uintptr_t)(align_bytes - 1U));
    pad = (size_t)(aligned_addr - cur_addr);

    if (pad > (arena->capacity_bytes - arena->offset_bytes)) {
        arena->alloc_failures += 1U;
        return PAL_ERR_CAPACITY;
    }
    start_off = arena->offset_bytes + pad;
    if (size_bytes > (arena->capacity_bytes - start_off)) {
        arena->alloc_failures += 1U;
        return PAL_ERR_CAPACITY;
    }

    arena->offset_bytes = start_off + size_bytes;
    if (arena->offset_bytes > arena->peak_bytes) {
        arena->peak_bytes = arena->offset_bytes;
    }
    *out_ptr = (void *)&arena->backing[start_off];
    return PAL_OK;
}

void pal_bump_arena_reset(pal_bump_arena_t *arena) {
    if (arena != NULL) {
        arena->offset_bytes = 0U;
    }
}

pal_status_t pal_mem_budget_config_default(pal_mem_budget_config_t *cfg, bool bounded, uint32_t budget_bytes) {
    if (cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (bounded && budget_bytes > PAL_DEVICE_SRAM_REF_BYTES) {
        return PAL_ERR_MEMORY_BUDGET;
    }
    cfg->total_budget_bytes = bounded ? budget_bytes : 0U;
    cfg->organism_struct_bytes = 64U;
    cfg->instruction_bytes = 4U;
    cfg->lineage_node_bytes = 24U;
    cfg->runtime_overhead_bytes = 512U;
    cfg->device_sram_ref_bytes = PAL_DEVICE_SRAM_REF_BYTES;
    cfg->has_budget_limit = bounded ? 1U : 0U;
    cfg->_pad[0] = 0U;
    cfg->_pad[1] = 0U;
    cfg->_pad[2] = 0U;
    return PAL_OK;
}

pal_status_t pal_mem_accountant_init(pal_mem_accountant_t *acct, const pal_mem_budget_config_t *cfg) {
    if (acct == NULL || cfg == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (cfg->has_budget_limit && cfg->total_budget_bytes > cfg->device_sram_ref_bytes) {
        return PAL_ERR_MEMORY_BUDGET;
    }
    acct->config.total_budget_bytes = cfg->total_budget_bytes;
    acct->config.organism_struct_bytes = cfg->organism_struct_bytes;
    acct->config.instruction_bytes = cfg->instruction_bytes;
    acct->config.lineage_node_bytes = cfg->lineage_node_bytes;
    acct->config.runtime_overhead_bytes = cfg->runtime_overhead_bytes;
    acct->config.device_sram_ref_bytes = cfg->device_sram_ref_bytes;
    acct->config.has_budget_limit = cfg->has_budget_limit;
    acct->config._pad[0] = 0U;
    acct->config._pad[1] = 0U;
    acct->config._pad[2] = 0U;
    acct->allocation_failures = 0U;
    return PAL_OK;
}

pal_status_t pal_mem_accountant_snapshot(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    pal_mem_snapshot_t *out_snap
) {
    uint32_t org_b;
    uint32_t gen_b;
    uint32_t lin_b;
    uint32_t t1;
    uint32_t t2;
    uint32_t total;

    if (acct == NULL || out_snap == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (!pal_u32_mul_checked(living_count, acct->config.organism_struct_bytes, &org_b) ||
        !pal_u32_mul_checked(living_genome_inst_sum, acct->config.instruction_bytes, &gen_b) ||
        !pal_u32_mul_checked(total_lineage_nodes, acct->config.lineage_node_bytes, &lin_b) ||
        !pal_u32_add_checked(acct->config.runtime_overhead_bytes, org_b, &t1) ||
        !pal_u32_add_checked(t1, gen_b, &t2) ||
        !pal_u32_add_checked(t2, lin_b, &total)) {
        return PAL_ERR_OVERFLOW;
    }

    out_snap->runtime_bytes = acct->config.runtime_overhead_bytes;
    out_snap->organism_metadata_bytes = org_b;
    out_snap->genome_bytes = gen_b;
    out_snap->lineage_bytes = lin_b;
    out_snap->total_used_bytes = total;
    out_snap->budget_bytes = acct->config.total_budget_bytes;
    out_snap->allocation_failures = acct->allocation_failures;
    out_snap->has_budget_limit = acct->config.has_budget_limit;
    out_snap->_pad[0] = 0U;
    out_snap->_pad[1] = 0U;
    out_snap->_pad[2] = 0U;
    return PAL_OK;
}

pal_status_t pal_mem_accountant_can_allocate_child(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    uint32_t child_genome_len,
    bool *out_allowed
) {
    pal_mem_snapshot_t snap;
    pal_status_t st;
    uint32_t child_gen_b;
    uint32_t needed_1;
    uint32_t needed;
    uint32_t projected;

    if (acct == NULL || out_allowed == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (acct->config.has_budget_limit == 0U) {
        *out_allowed = true;
        return PAL_OK;
    }
    st = pal_mem_accountant_snapshot(acct, living_count, living_genome_inst_sum, total_lineage_nodes, &snap);
    if (st != PAL_OK) {
        return st;
    }
    if (!pal_u32_mul_checked(child_genome_len, acct->config.instruction_bytes, &child_gen_b) ||
        !pal_u32_add_checked(acct->config.organism_struct_bytes, child_gen_b, &needed_1) ||
        !pal_u32_add_checked(needed_1, acct->config.lineage_node_bytes, &needed) ||
        !pal_u32_add_checked(snap.total_used_bytes, needed, &projected)) {
        return PAL_ERR_OVERFLOW;
    }
    *out_allowed = (projected <= acct->config.total_budget_bytes);
    return PAL_OK;
}

pal_status_t pal_mem_accountant_can_grow_genome(
    const pal_mem_accountant_t *acct,
    uint32_t living_count,
    uint32_t living_genome_inst_sum,
    uint32_t total_lineage_nodes,
    uint32_t extra_instructions,
    bool *out_allowed
) {
    pal_mem_snapshot_t snap;
    pal_status_t st;
    uint32_t needed;
    uint32_t projected;

    if (acct == NULL || out_allowed == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (acct->config.has_budget_limit == 0U || extra_instructions == 0U) {
        *out_allowed = true;
        return PAL_OK;
    }
    st = pal_mem_accountant_snapshot(acct, living_count, living_genome_inst_sum, total_lineage_nodes, &snap);
    if (st != PAL_OK) {
        return st;
    }
    if (!pal_u32_mul_checked(extra_instructions, acct->config.instruction_bytes, &needed) ||
        !pal_u32_add_checked(snap.total_used_bytes, needed, &projected)) {
        return PAL_ERR_OVERFLOW;
    }
    *out_allowed = (projected <= acct->config.total_budget_bytes);
    return PAL_OK;
}

void pal_mem_accountant_record_failure(pal_mem_accountant_t *acct) {
    if (acct != NULL) {
        acct->allocation_failures += 1U;
    }
}
