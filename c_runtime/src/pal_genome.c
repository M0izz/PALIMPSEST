#include "palimpsest/pal_genome.h"

pal_status_t pal_genome_init(
    pal_genome_t *genome,
    const pal_instruction_t *insns,
    size_t length,
    uint16_t min_length,
    uint16_t max_length
) {
    size_t i;

    if (genome == NULL || insns == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (min_length < PAL_MIN_GENOME_LEN || max_length < min_length || max_length > PAL_MAX_GENOME_LEN) {
        return PAL_ERR_INVALID_ARG;
    }
    if (length < (size_t)min_length || length > (size_t)max_length) {
        return PAL_ERR_GENOME_LENGTH;
    }

    for (i = 0U; i < length; ++i) {
        pal_status_t st = pal_isa_validate_instruction(insns[i]);
        if (st != PAL_OK) {
            return st;
        }
    }

    genome->length = (uint16_t)length;
    for (i = 0U; i < length; ++i) {
        genome->code[i] = insns[i];
    }
    for (i = length; i < (size_t)PAL_MAX_GENOME_LEN; ++i) {
        genome->code[i].opcode = (uint8_t)PAL_OP_NOOP;
        genome->code[i].operand = 0;
    }
    return PAL_OK;
}

pal_status_t pal_genome_validate(
    const pal_genome_t *genome,
    uint16_t min_length,
    uint16_t max_length
) {
    size_t i;

    if (genome == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (min_length < PAL_MIN_GENOME_LEN || max_length < min_length || max_length > PAL_MAX_GENOME_LEN) {
        return PAL_ERR_INVALID_ARG;
    }
    if (genome->length < min_length || genome->length > max_length) {
        return PAL_ERR_GENOME_LENGTH;
    }

    for (i = 0U; i < (size_t)genome->length; ++i) {
        pal_status_t st = pal_isa_validate_instruction(genome->code[i]);
        if (st != PAL_OK) {
            return st;
        }
    }
    return PAL_OK;
}

pal_status_t pal_genome_get(
    const pal_genome_t *genome,
    size_t index,
    pal_instruction_t *out_inst
) {
    if (genome == NULL || out_inst == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    if (genome->length > PAL_MAX_GENOME_LEN) {
        return PAL_ERR_GENOME_LENGTH;
    }
    if (index >= (size_t)genome->length) {
        return PAL_ERR_OUT_OF_BOUNDS;
    }
    *out_inst = genome->code[index];
    return PAL_OK;
}

pal_status_t pal_genome_copy(pal_genome_t *dst, const pal_genome_t *src) {
    pal_status_t st;

    if (dst == NULL || src == NULL) {
        return PAL_ERR_NULL_ARG;
    }
    st = pal_genome_validate(src, PAL_MIN_GENOME_LEN, PAL_MAX_GENOME_LEN);
    if (st != PAL_OK) {
        return st;
    }
    return pal_genome_init(dst, src->code, (size_t)src->length, PAL_MIN_GENOME_LEN, PAL_MAX_GENOME_LEN);
}

bool pal_genome_equal(const pal_genome_t *a, const pal_genome_t *b) {
    size_t i;

    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->length != b->length || a->length > PAL_MAX_GENOME_LEN) {
        return false;
    }
    for (i = 0U; i < (size_t)a->length; ++i) {
        if (!pal_isa_instructions_equal(a->code[i], b->code[i])) {
            return false;
        }
    }
    return true;
}

pal_status_t pal_genome_init_default_forager(pal_genome_t *genome) {
    static const pal_instruction_t forager_prog[8] = {
        { PAL_OP_SENSE,      2 },
        { PAL_OP_MOVE,       4 },
        { PAL_OP_GATHER,     0 },
        { PAL_OP_METABOLIZE, 0 },
        { PAL_OP_SKIP_IF,    3 },
        { PAL_OP_HALT,       0 },
        { PAL_OP_REPRODUCE,  0 },
        { PAL_OP_HALT,       0 }
    };
    return pal_genome_init(genome, forager_prog, 8U, PAL_MIN_GENOME_LEN, PAL_MAX_GENOME_LEN);
}
