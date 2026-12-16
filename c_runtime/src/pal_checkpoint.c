#include "palimpsest/pal_checkpoint.h"

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint64_t commit_seq;
    uint32_t payload_len;
    uint32_t payload_crc32;
    uint32_t tick;
    uint32_t header_crc32;
} pal_ckpt_header_t; /* 32 bytes */

typedef struct {
    uint32_t footer_magic;
    uint32_t state; /* 1 = committed */
    uint64_t commit_seq;
    uint32_t payload_len;
    uint32_t payload_crc32;
    uint32_t header_crc32;
    uint32_t footer_crc32;
} pal_ckpt_footer_t; /* 32 bytes */

typedef struct {
    pal_sim_config_t      config;
    pal_prng_t            rng;
    pal_mem_accountant_t  memory_accountant;
    pal_env_config_t      env_config;
    uint64_t              env_total_resources_consumed;
    uint64_t              env_total_resources_replenished;

    uint32_t              living_count;
    uint32_t              lineage_count;
    uint32_t              lineage_max_depth;
    int32_t               next_organism_id;
    uint32_t              peak_population;
    uint32_t              current_tick;
    uint32_t              ticks_executed;
    uint32_t              extinct_at_tick;
    uint32_t              lineage_exhausted_tick;
    uint32_t              peak_memory_used_bytes;
    uint32_t              final_memory_used_bytes;
    uint32_t              init_alloc_failures;

    uint32_t              total_births;
    uint32_t              total_deaths;
    uint32_t              total_execution_throttles;
    uint32_t              total_instructions_attempted;
    uint32_t              total_instructions_executed;
    uint32_t              total_instructions_blocked_by_budget;
    uint32_t              total_instructions_rejected_by_energy;
    uint32_t              total_reproduction_attempts;

    uint64_t              cumulative_virtual_cost;
    uint32_t              cumulative_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              cumulative_throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              cumulative_energy_rejected_instruction_counts[PAL_NUM_OPCODES];
    uint32_t              total_reproduction_failures_by_reason[PAL_NUM_REPRO_FAIL_REASONS];

    uint32_t              deceased_count_total;
    uint64_t              deceased_age_sum_total;
    uint64_t              total_mutations_all_orgs;
    uint64_t              lifetime_virtual_cost_all_orgs;
    uint64_t              executing_organism_ticks_total;
    uint32_t              max_generation_reached;
    uint32_t              max_cohort_generation;
    pal_gen_cohort_t      cohorts[PAL_MAX_GEN_COHORTS];

    uint8_t               initialized;
    uint8_t               has_extinct;
    uint8_t               lineage_capacity_exhausted;
    uint8_t               cohort_overflowed;
} pal_ckpt_fixed_body_t;

typedef struct {
    uint16_t       org_slot;
    uint16_t       genome_slot;
    pal_organism_t org;
    pal_genome_t   genome;
} pal_ckpt_living_entry_t;

typedef struct {
    const pal_hal_t *hal;
    uint32_t         slot_base;
    uint32_t         page_idx;
    uint32_t         fill;
    uint32_t         pages_written;
    uint32_t         crc;
    uint8_t          buf[PAL_HAL_NV_PAGE_SIZE];
} ckpt_page_writer_t;

static void le32_put(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t le32_get(const uint8_t *src) {
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) | ((uint32_t)src[3] << 24U);
}

static void le64_put(uint8_t *dst, uint64_t v) {
    le32_put(dst, (uint32_t)(v & UINT64_C(0xFFFFFFFF)));
    le32_put(dst + 4U, (uint32_t)(v >> 32U));
}

static uint64_t le64_get(const uint8_t *src) {
    return ((uint64_t)le32_get(src + 4U) << 32U) | (uint64_t)le32_get(src);
}

static void le16_put(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static uint16_t le16_get(const uint8_t *src) {
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8U));
}

static void encode_header(const pal_ckpt_header_t *h, uint8_t out[PAL_HAL_NV_PAGE_SIZE]) {
    uint32_t hcrc;
    le32_put(out + 0U, h->magic);
    le16_put(out + 4U, h->version);
    le16_put(out + 6U, h->reserved);
    le64_put(out + 8U, h->commit_seq);
    le32_put(out + 16U, h->payload_len);
    le32_put(out + 20U, h->payload_crc32);
    le32_put(out + 24U, h->tick);
    hcrc = pal_crc32_update(0U, out, 28U);
    le32_put(out + 28U, hcrc);
}

static bool decode_validate_header(const uint8_t in[PAL_HAL_NV_PAGE_SIZE], uint32_t max_payload, pal_ckpt_header_t *out) {
    uint32_t hcrc = pal_crc32_update(0U, in, 28U);
    out->magic = le32_get(in + 0U);
    out->version = le16_get(in + 4U);
    out->reserved = le16_get(in + 6U);
    out->commit_seq = le64_get(in + 8U);
    out->payload_len = le32_get(in + 16U);
    out->payload_crc32 = le32_get(in + 20U);
    out->tick = le32_get(in + 24U);
    out->header_crc32 = le32_get(in + 28U);

    if (out->magic != PAL_CKPT_MAGIC || out->version != PAL_CKPT_VERSION || out->commit_seq == 0U) {
        return false;
    }
    if (out->header_crc32 != hcrc) {
        return false;
    }
    if (out->payload_len < (uint32_t)sizeof(pal_ckpt_fixed_body_t) || out->payload_len > max_payload) {
        return false;
    }
    return true;
}

static void encode_footer(const pal_ckpt_footer_t *f, uint8_t out[PAL_HAL_NV_PAGE_SIZE]) {
    uint32_t fcrc;
    le32_put(out + 0U, f->footer_magic);
    le32_put(out + 4U, f->state);
    le64_put(out + 8U, f->commit_seq);
    le32_put(out + 16U, f->payload_len);
    le32_put(out + 20U, f->payload_crc32);
    le32_put(out + 24U, f->header_crc32);
    fcrc = pal_crc32_update(0U, out, 28U);
    le32_put(out + 28U, fcrc);
}

static bool decode_validate_footer(const uint8_t in[PAL_HAL_NV_PAGE_SIZE], pal_ckpt_footer_t *out) {
    uint32_t fcrc = pal_crc32_update(0U, in, 28U);
    out->footer_magic = le32_get(in + 0U);
    out->state = le32_get(in + 4U);
    out->commit_seq = le64_get(in + 8U);
    out->payload_len = le32_get(in + 16U);
    out->payload_crc32 = le32_get(in + 20U);
    out->header_crc32 = le32_get(in + 24U);
    out->footer_crc32 = le32_get(in + 28U);

    if (out->footer_magic != PAL_CKPT_FOOTER_MAGIC || out->state != 1U) {
        return false;
    }
    return (out->footer_crc32 == fcrc);
}

static void fill_fixed_body(const pal_sim_t *sim, pal_ckpt_fixed_body_t *b) {
    const uint8_t *zsrc = (const uint8_t *)b;
    uint8_t *bdst = (uint8_t *)b;
    size_t i;
    (void)zsrc;
    for (i = 0U; i < sizeof(*b); ++i) {
        bdst[i] = 0U;
    }
    b->config = sim->config;
    b->rng = sim->rng;
    b->memory_accountant = sim->memory_accountant;
    b->env_config = sim->env.config;
    b->env_total_resources_consumed = sim->env.total_resources_consumed;
    b->env_total_resources_replenished = sim->env.total_resources_replenished;

    b->living_count = sim->living_count;
    b->lineage_count = sim->lineage.count;
    b->lineage_max_depth = sim->lineage.max_depth;
    b->next_organism_id = sim->next_organism_id;
    b->peak_population = sim->peak_population;
    b->current_tick = sim->current_tick;
    b->ticks_executed = sim->ticks_executed;
    b->extinct_at_tick = sim->extinct_at_tick;
    b->lineage_exhausted_tick = sim->lineage_exhausted_tick;
    b->peak_memory_used_bytes = sim->peak_memory_used_bytes;
    b->final_memory_used_bytes = sim->final_memory_used_bytes;
    b->init_alloc_failures = sim->init_alloc_failures;

    b->total_births = sim->total_births;
    b->total_deaths = sim->total_deaths;
    b->total_execution_throttles = sim->total_execution_throttles;
    b->total_instructions_attempted = sim->total_instructions_attempted;
    b->total_instructions_executed = sim->total_instructions_executed;
    b->total_instructions_blocked_by_budget = sim->total_instructions_blocked_by_budget;
    b->total_instructions_rejected_by_energy = sim->total_instructions_rejected_by_energy;
    b->total_reproduction_attempts = sim->total_reproduction_attempts;

    b->cumulative_virtual_cost = sim->cumulative_virtual_cost;
    for (i = 0U; i < PAL_NUM_OPCODES; ++i) {
        b->cumulative_instruction_counts[i] = sim->cumulative_instruction_counts[i];
        b->cumulative_throttled_instruction_counts[i] = sim->cumulative_throttled_instruction_counts[i];
        b->cumulative_energy_rejected_instruction_counts[i] = sim->cumulative_energy_rejected_instruction_counts[i];
    }
    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        b->total_reproduction_failures_by_reason[i] = sim->total_reproduction_failures_by_reason[i];
    }
    b->deceased_count_total = sim->deceased_count_total;
    b->deceased_age_sum_total = sim->deceased_age_sum_total;
    b->total_mutations_all_orgs = sim->total_mutations_all_orgs;
    b->lifetime_virtual_cost_all_orgs = sim->lifetime_virtual_cost_all_orgs;
    b->executing_organism_ticks_total = sim->executing_organism_ticks_total;
    b->max_generation_reached = sim->max_generation_reached;
    b->max_cohort_generation = sim->max_cohort_generation;
    for (i = 0U; i < PAL_MAX_GEN_COHORTS; ++i) {
        b->cohorts[i] = sim->cohorts[i];
    }
    b->initialized = sim->initialized;
    b->has_extinct = sim->has_extinct;
    b->lineage_capacity_exhausted = sim->lineage_capacity_exhausted;
    b->cohort_overflowed = sim->cohort_overflowed;
}

static pal_status_t writer_push_bytes(ckpt_page_writer_t *w, const void *data, size_t len, bool write_nv) {
    const uint8_t *p = (const uint8_t *)data;
    size_t i = 0U;

    w->crc = pal_crc32_update(w->crc, p, len);
    if (!write_nv) {
        w->fill += (uint32_t)len;
        return PAL_OK;
    }

    while (i < len) {
        size_t take = PAL_HAL_NV_PAGE_SIZE - w->fill;
        if ((len - i) < take) {
            take = len - i;
        }
        {
            size_t k;
            for (k = 0U; k < take; ++k) {
                w->buf[w->fill + k] = p[i + k];
            }
        }
        w->fill += (uint32_t)take;
        i += take;
        if (w->fill == PAL_HAL_NV_PAGE_SIZE) {
            pal_status_t st = pal_hal_nv_write_page(
                w->hal,
                w->slot_base + PAL_HAL_NV_PAGE_SIZE + w->page_idx * PAL_HAL_NV_PAGE_SIZE,
                w->buf
            );
            if (st != PAL_OK) {
                return st;
            }
            w->page_idx += 1U;
            w->pages_written += 1U;
            w->fill = 0U;
        }
    }
    return PAL_OK;
}

static pal_status_t writer_flush_pad(ckpt_page_writer_t *w) {
    if (w->fill == 0U) {
        return PAL_OK;
    }
    while (w->fill < PAL_HAL_NV_PAGE_SIZE) {
        w->buf[w->fill++] = 0xFFU;
    }
    {
        pal_status_t st = pal_hal_nv_write_page(
            w->hal,
            w->slot_base + PAL_HAL_NV_PAGE_SIZE + w->page_idx * PAL_HAL_NV_PAGE_SIZE,
            w->buf
        );
        if (st != PAL_OK) {
            return st;
        }
        w->page_idx += 1U;
        w->pages_written += 1U;
        w->fill = 0U;
    }
    return PAL_OK;
}

static pal_status_t stream_sim_payload(const pal_sim_t *sim, ckpt_page_writer_t *w, bool write_nv) {
    pal_ckpt_fixed_body_t fixed;
    uint32_t n_cells;
    uint32_t i;
    pal_status_t st;

    fill_fixed_body(sim, &fixed);
    st = writer_push_bytes(w, &fixed, sizeof(fixed), write_nv);
    if (st != PAL_OK) {
        return st;
    }

    n_cells = (uint32_t)sim->env.config.width * (uint32_t)sim->env.config.height;
    if (n_cells > PAL_MAX_GRID_CELLS) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    if (n_cells > 0U) {
        st = writer_push_bytes(w, sim->env.cells, (size_t)n_cells * sizeof(pal_cell_t), write_nv);
        if (st != PAL_OK) {
            return st;
        }
    }

    for (i = 0U; i < sim->living_count; ++i) {
        pal_ckpt_living_entry_t ent;
        uint8_t *ep = (uint8_t *)&ent;
        size_t z;
        uint16_t os = sim->living_slots[i];
        uint16_t gs;
        for (z = 0U; z < sizeof(ent); ++z) {
            ep[z] = 0U;
        }
        if (os >= PAL_MAX_POPULATION) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        gs = sim->organisms[os].genome_slot;
        if (gs >= PAL_MAX_POPULATION) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        ent.org_slot = os;
        ent.genome_slot = gs;
        ent.org = sim->organisms[os];
        ent.genome = sim->genomes[gs];
        st = writer_push_bytes(w, &ent, sizeof(ent), write_nv);
        if (st != PAL_OK) {
            return st;
        }
    }

    if (sim->lineage.count > 0U) {
        if (sim->lineage.count > PAL_MAX_LINEAGE_NODES) {
            return PAL_ERR_OUT_OF_BOUNDS;
        }
        st = writer_push_bytes(
            w,
            sim->lineage.nodes,
            (size_t)sim->lineage.count * sizeof(pal_lineage_node_t),
            write_nv
        );
        if (st != PAL_OK) {
            return st;
        }
    }

    if (write_nv) {
        st = writer_flush_pad(w);
        if (st != PAL_OK) {
            return st;
        }
    }
    return PAL_OK;
}

void pal_checkpoint_layout_default(pal_checkpoint_layout_t *layout) {
    if (layout == NULL) {
        return;
    }
    layout->region_offset = 0U;
    layout->slot_stride_bytes = PAL_CKPT_MIN_SLOT_BYTES;
}

pal_status_t pal_checkpoint_layout_validate(const pal_checkpoint_layout_t *layout) {
    if (layout == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if ((layout->region_offset & (PAL_HAL_NV_PAGE_SIZE - 1U)) != 0U ||
        (layout->slot_stride_bytes & (PAL_HAL_NV_PAGE_SIZE - 1U)) != 0U ||
        layout->slot_stride_bytes < PAL_CKPT_MIN_SLOT_BYTES) {
        return PAL_ERR_INVALID_ARG;
    }
    if (layout->region_offset > (UINT32_MAX - 2U * layout->slot_stride_bytes)) {
        return PAL_ERR_OVERFLOW;
    }
    return PAL_OK;
}

pal_status_t pal_checkpoint_measure(
    const pal_sim_t *sim,
    uint32_t *out_payload_bytes,
    uint32_t *out_total_pages
) {
    ckpt_page_writer_t cw;
    uint32_t payload_pages;
    pal_status_t st;

    if (sim == NULL || out_payload_bytes == NULL || out_total_pages == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (sim->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    cw.hal = NULL;
    cw.slot_base = 0U;
    cw.page_idx = 0U;
    cw.fill = 0U;
    cw.pages_written = 0U;
    cw.crc = 0U;
    st = stream_sim_payload(sim, &cw, false);
    if (st != PAL_OK) {
        return st;
    }
    payload_pages = (cw.fill + PAL_HAL_NV_PAGE_SIZE - 1U) / PAL_HAL_NV_PAGE_SIZE;
    *out_payload_bytes = cw.fill;
    *out_total_pages = payload_pages + 3U; /* 1 invalidate + 1 header + payload_pages + 1 commit footer */
    return PAL_OK;
}

static pal_status_t verify_slot_payload_crc(
    const pal_hal_t *hal,
    uint32_t payload_offset,
    uint32_t payload_len,
    uint32_t expected_crc,
    bool *out_ok
) {
    uint8_t chunk[256];
    uint32_t rem = payload_len;
    uint32_t off = payload_offset;
    uint32_t crc = 0U;

    *out_ok = false;
    while (rem > 0U) {
        uint32_t take = (rem > (uint32_t)sizeof(chunk)) ? (uint32_t)sizeof(chunk) : rem;
        pal_status_t st = pal_hal_nv_read(hal, off, chunk, (size_t)take);
        if (st != PAL_OK) {
            return st;
        }
        crc = pal_crc32_update(crc, chunk, (size_t)take);
        off += take;
        rem -= take;
    }
    *out_ok = (crc == expected_crc);
    return PAL_OK;
}

pal_status_t pal_checkpoint_probe(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    pal_checkpoint_slot_info_t out_slots[2],
    int32_t *out_best_slot_idx
) {
    pal_status_t st;
    uint32_t max_payload;
    uint32_t s;
    int32_t best = -1;
    uint64_t best_seq = 0U;

    if (hal == NULL || layout == NULL || out_slots == NULL || out_best_slot_idx == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_checkpoint_layout_validate(layout);
    if (st != PAL_OK) {
        return st;
    }
    max_payload = layout->slot_stride_bytes - 2U * PAL_HAL_NV_PAGE_SIZE;

    for (s = 0U; s < 2U; ++s) {
        uint32_t sbase = layout->region_offset + s * layout->slot_stride_bytes;
        uint8_t hraw[PAL_HAL_NV_PAGE_SIZE];
        uint8_t fraw[PAL_HAL_NV_PAGE_SIZE];
        pal_ckpt_header_t hdr;
        pal_ckpt_footer_t ftr;
        bool crc_ok = false;

        out_slots[s].valid = 0U;
        out_slots[s]._pad[0] = 0U;
        out_slots[s]._pad[1] = 0U;
        out_slots[s]._pad[2] = 0U;
        out_slots[s].slot_index = s;
        out_slots[s].commit_seq = 0U;
        out_slots[s].tick = 0U;
        out_slots[s].payload_len = 0U;
        out_slots[s].payload_crc32 = 0U;

        st = pal_hal_nv_read(hal, sbase, hraw, PAL_HAL_NV_PAGE_SIZE);
        if (st != PAL_OK) {
            return st;
        }
        st = pal_hal_nv_read(hal, sbase + layout->slot_stride_bytes - PAL_HAL_NV_PAGE_SIZE, fraw, PAL_HAL_NV_PAGE_SIZE);
        if (st != PAL_OK) {
            return st;
        }

        if (!decode_validate_header(hraw, max_payload, &hdr)) {
            continue;
        }
        if (!decode_validate_footer(fraw, &ftr)) {
            continue;
        }
        if (ftr.commit_seq != hdr.commit_seq ||
            ftr.payload_len != hdr.payload_len ||
            ftr.payload_crc32 != hdr.payload_crc32 ||
            ftr.header_crc32 != hdr.header_crc32) {
            continue;
        }

        st = verify_slot_payload_crc(hal, sbase + PAL_HAL_NV_PAGE_SIZE, hdr.payload_len, hdr.payload_crc32, &crc_ok);
        if (st != PAL_OK) {
            return st;
        }
        if (!crc_ok) {
            continue;
        }

        out_slots[s].valid = 1U;
        out_slots[s].commit_seq = hdr.commit_seq;
        out_slots[s].tick = hdr.tick;
        out_slots[s].payload_len = hdr.payload_len;
        out_slots[s].payload_crc32 = hdr.payload_crc32;

        if (hdr.commit_seq > best_seq) {
            best_seq = hdr.commit_seq;
            best = (int32_t)s;
        }
    }

    *out_best_slot_idx = best;
    return PAL_OK;
}

pal_status_t pal_checkpoint_save(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    const pal_sim_t *sim,
    pal_checkpoint_save_result_t *out_result
) {
    pal_checkpoint_slot_info_t slots[2];
    int32_t best = -1;
    uint32_t target_slot;
    uint64_t next_seq;
    uint32_t sbase;
    ckpt_page_writer_t cw;
    pal_ckpt_header_t hdr;
    pal_ckpt_footer_t ftr;
    uint8_t page[PAL_HAL_NV_PAGE_SIZE];
    uint32_t i;
    pal_status_t st;

    if (hal == NULL || layout == NULL || sim == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (sim->initialized == 0U) {
        return PAL_ERR_INVALID_ARG;
    }
    st = pal_checkpoint_probe(hal, layout, slots, &best);
    if (st != PAL_OK) {
        return st;
    }

    if (best < 0) {
        target_slot = 0U;
        next_seq = UINT64_C(1);
    } else {
        target_slot = (best == 0) ? 1U : 0U;
        next_seq = slots[best].commit_seq + UINT64_C(1);
    }
    sbase = layout->region_offset + target_slot * layout->slot_stride_bytes;

    /* Pass 1 (dry run): exact payload length and CRC32 without touching NV */
    cw.hal = hal;
    cw.slot_base = sbase;
    cw.page_idx = 0U;
    cw.fill = 0U;
    cw.pages_written = 0U;
    cw.crc = 0U;
    st = stream_sim_payload(sim, &cw, false);
    if (st != PAL_OK) {
        return st;
    }
    if (cw.fill > (layout->slot_stride_bytes - 2U * PAL_HAL_NV_PAGE_SIZE)) {
        return PAL_ERR_CAPACITY;
    }

    hdr.magic = PAL_CKPT_MAGIC;
    hdr.version = PAL_CKPT_VERSION;
    hdr.reserved = 0U;
    hdr.commit_seq = next_seq;
    hdr.payload_len = cw.fill;
    hdr.payload_crc32 = cw.crc;
    hdr.tick = sim->current_tick;
    encode_header(&hdr, page);
    hdr.header_crc32 = le32_get(page + 28U);

    /* Stage 1: Invalidate target slot's previous commit footer first */
    {
        uint8_t erase_page[PAL_HAL_NV_PAGE_SIZE];
        for (i = 0U; i < PAL_HAL_NV_PAGE_SIZE; ++i) {
            erase_page[i] = 0xFFU;
        }
        st = pal_hal_nv_write_page(hal, sbase + layout->slot_stride_bytes - PAL_HAL_NV_PAGE_SIZE, erase_page);
        if (st != PAL_OK) {
            return st;
        }
    }

    /* Stage 2: Write 32B header page */
    st = pal_hal_nv_write_page(hal, sbase, page);
    if (st != PAL_OK) {
        return st;
    }

    /* Stage 3: Stream payload as exact 32B aligned pages */
    cw.page_idx = 0U;
    cw.fill = 0U;
    cw.pages_written = 2U; /* footer invalidate + header */
    cw.crc = 0U;
    st = stream_sim_payload(sim, &cw, true);
    if (st != PAL_OK) {
        return st;
    }

    /* Stage 4: Write atomic 32B commit footer LAST */
    ftr.footer_magic = PAL_CKPT_FOOTER_MAGIC;
    ftr.state = 1U;
    ftr.commit_seq = next_seq;
    ftr.payload_len = hdr.payload_len;
    ftr.payload_crc32 = hdr.payload_crc32;
    ftr.header_crc32 = hdr.header_crc32;
    encode_footer(&ftr, page);
    st = pal_hal_nv_write_page(hal, sbase + layout->slot_stride_bytes - PAL_HAL_NV_PAGE_SIZE, page);
    if (st != PAL_OK) {
        return st;
    }
    cw.pages_written += 1U;

    if (out_result != NULL) {
        out_result->slot_used = target_slot;
        out_result->commit_seq = next_seq;
        out_result->bytes_written = hdr.payload_len + 2U * PAL_HAL_NV_PAGE_SIZE;
        out_result->pages_written = cw.pages_written;
    }
    return PAL_OK;
}

pal_status_t pal_checkpoint_recover(
    const pal_hal_t *hal,
    const pal_checkpoint_layout_t *layout,
    pal_sim_t *out_sim,
    pal_checkpoint_slot_info_t *out_loaded_info
) {
    pal_checkpoint_slot_info_t slots[2];
    int32_t best = -1;
    uint32_t p_off;
    pal_ckpt_fixed_body_t fixed;
    uint32_t n_cells;
    uint32_t expected_len;
    uint32_t i;
    uint8_t *sim_bytes;
    pal_status_t st;

    if (hal == NULL || layout == NULL || out_sim == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_checkpoint_probe(hal, layout, slots, &best);
    if (st != PAL_OK) {
        return st;
    }
    if (best < 0) {
        return PAL_ERR_CORRUPT;
    }

    p_off = layout->region_offset + (uint32_t)best * layout->slot_stride_bytes + PAL_HAL_NV_PAGE_SIZE;
    st = pal_hal_nv_read(hal, p_off, (uint8_t *)&fixed, sizeof(fixed));
    if (st != PAL_OK) {
        return st;
    }
    p_off += (uint32_t)sizeof(fixed);

    if (fixed.initialized == 0U ||
        fixed.living_count > PAL_MAX_POPULATION ||
        fixed.lineage_count > PAL_MAX_LINEAGE_NODES) {
        return PAL_ERR_CORRUPT;
    }
    if (pal_sim_config_validate(&fixed.config) != PAL_OK) {
        return PAL_ERR_CORRUPT;
    }
    n_cells = (uint32_t)fixed.env_config.width * (uint32_t)fixed.env_config.height;
    if (n_cells > PAL_MAX_GRID_CELLS) {
        return PAL_ERR_CORRUPT;
    }
    expected_len = (uint32_t)sizeof(pal_ckpt_fixed_body_t) +
                   n_cells * (uint32_t)sizeof(pal_cell_t) +
                   fixed.living_count * (uint32_t)sizeof(pal_ckpt_living_entry_t) +
                   fixed.lineage_count * (uint32_t)sizeof(pal_lineage_node_t);
    if (expected_len != slots[best].payload_len) {
        return PAL_ERR_CORRUPT;
    }

    /* All structural & CRC validation succeeded; now cleanly reconstruct out_sim */
    sim_bytes = (uint8_t *)out_sim;
    for (i = 0U; i < (uint32_t)sizeof(*out_sim); ++i) {
        sim_bytes[i] = 0U;
    }

    out_sim->config = fixed.config;
    out_sim->rng = fixed.rng;
    out_sim->memory_accountant = fixed.memory_accountant;
    out_sim->env.config = fixed.env_config;
    out_sim->env.total_resources_consumed = fixed.env_total_resources_consumed;
    out_sim->env.total_resources_replenished = fixed.env_total_resources_replenished;

    if (n_cells > 0U) {
        st = pal_hal_nv_read(hal, p_off, (uint8_t *)out_sim->env.cells, (size_t)n_cells * sizeof(pal_cell_t));
        if (st != PAL_OK) {
            return st;
        }
        p_off += n_cells * (uint32_t)sizeof(pal_cell_t);
    }

    st = pal_slot_arena_init(
        &out_sim->org_arena,
        (void *)out_sim->organisms,
        out_sim->org_in_use,
        PAL_MAX_POPULATION,
        (uint32_t)sizeof(pal_organism_t)
    );
    if (st != PAL_OK) {
        return st;
    }
    st = pal_slot_arena_init(
        &out_sim->genome_arena,
        (void *)out_sim->genomes,
        out_sim->genome_in_use,
        PAL_MAX_POPULATION,
        (uint32_t)sizeof(pal_genome_t)
    );
    if (st != PAL_OK) {
        return st;
    }
    for (i = 0U; i < PAL_MAX_POPULATION; ++i) {
        out_sim->organisms[i].organism_id = PAL_INVALID_ORGANISM_ID;
        out_sim->organisms[i].genome_slot = PAL_INVALID_SLOT;
        out_sim->living_slots[i] = PAL_INVALID_SLOT;
        out_sim->turn_order_scratch[i] = PAL_INVALID_SLOT;
        out_sim->new_children_slots[i] = PAL_INVALID_SLOT;
    }

    out_sim->living_count = fixed.living_count;
    for (i = 0U; i < fixed.living_count; ++i) {
        pal_ckpt_living_entry_t ent;
        st = pal_hal_nv_read(hal, p_off, (uint8_t *)&ent, sizeof(ent));
        if (st != PAL_OK) {
            return st;
        }
        p_off += (uint32_t)sizeof(ent);
        if (ent.org_slot >= PAL_MAX_POPULATION || ent.genome_slot >= PAL_MAX_POPULATION ||
            out_sim->org_in_use[ent.org_slot] != 0U || out_sim->genome_in_use[ent.genome_slot] != 0U) {
            return PAL_ERR_CORRUPT;
        }
        out_sim->organisms[ent.org_slot] = ent.org;
        out_sim->genomes[ent.genome_slot] = ent.genome;
        out_sim->org_in_use[ent.org_slot] = 1U;
        out_sim->genome_in_use[ent.genome_slot] = 1U;
        out_sim->living_slots[i] = ent.org_slot;
    }
    out_sim->org_arena.used_count = fixed.living_count;
    out_sim->genome_arena.used_count = fixed.living_count;

    pal_lineage_init(&out_sim->lineage);
    out_sim->lineage.count = fixed.lineage_count;
    out_sim->lineage.max_depth = fixed.lineage_max_depth;
    if (fixed.lineage_count > 0U) {
        st = pal_hal_nv_read(
            hal,
            p_off,
            (uint8_t *)out_sim->lineage.nodes,
            (size_t)fixed.lineage_count * sizeof(pal_lineage_node_t)
        );
        if (st != PAL_OK) {
            return st;
        }
    }

    out_sim->next_organism_id = fixed.next_organism_id;
    out_sim->peak_population = fixed.peak_population;
    out_sim->current_tick = fixed.current_tick;
    out_sim->ticks_executed = fixed.ticks_executed;
    out_sim->extinct_at_tick = fixed.extinct_at_tick;
    out_sim->lineage_exhausted_tick = fixed.lineage_exhausted_tick;
    out_sim->peak_memory_used_bytes = fixed.peak_memory_used_bytes;
    out_sim->final_memory_used_bytes = fixed.final_memory_used_bytes;
    out_sim->init_alloc_failures = fixed.init_alloc_failures;
    out_sim->total_births = fixed.total_births;
    out_sim->total_deaths = fixed.total_deaths;
    out_sim->total_execution_throttles = fixed.total_execution_throttles;
    out_sim->total_instructions_attempted = fixed.total_instructions_attempted;
    out_sim->total_instructions_executed = fixed.total_instructions_executed;
    out_sim->total_instructions_blocked_by_budget = fixed.total_instructions_blocked_by_budget;
    out_sim->total_instructions_rejected_by_energy = fixed.total_instructions_rejected_by_energy;
    out_sim->total_reproduction_attempts = fixed.total_reproduction_attempts;
    out_sim->cumulative_virtual_cost = fixed.cumulative_virtual_cost;
    for (i = 0U; i < PAL_NUM_OPCODES; ++i) {
        out_sim->cumulative_instruction_counts[i] = fixed.cumulative_instruction_counts[i];
        out_sim->cumulative_throttled_instruction_counts[i] = fixed.cumulative_throttled_instruction_counts[i];
        out_sim->cumulative_energy_rejected_instruction_counts[i] =
            fixed.cumulative_energy_rejected_instruction_counts[i];
    }
    for (i = 0U; i < PAL_NUM_REPRO_FAIL_REASONS; ++i) {
        out_sim->total_reproduction_failures_by_reason[i] = fixed.total_reproduction_failures_by_reason[i];
    }
    out_sim->deceased_count_total = fixed.deceased_count_total;
    out_sim->deceased_age_sum_total = fixed.deceased_age_sum_total;
    out_sim->total_mutations_all_orgs = fixed.total_mutations_all_orgs;
    out_sim->lifetime_virtual_cost_all_orgs = fixed.lifetime_virtual_cost_all_orgs;
    out_sim->executing_organism_ticks_total = fixed.executing_organism_ticks_total;
    out_sim->max_generation_reached = fixed.max_generation_reached;
    out_sim->max_cohort_generation = fixed.max_cohort_generation;
    for (i = 0U; i < PAL_MAX_GEN_COHORTS; ++i) {
        out_sim->cohorts[i] = fixed.cohorts[i];
    }
    out_sim->initialized = fixed.initialized;
    out_sim->has_extinct = fixed.has_extinct;
    out_sim->lineage_capacity_exhausted = fixed.lineage_capacity_exhausted;
    out_sim->cohort_overflowed = fixed.cohort_overflowed;

    if (out_loaded_info != NULL) {
        *out_loaded_info = slots[best];
    }
    return PAL_OK;
}
