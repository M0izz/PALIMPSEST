#include "palimpsest/pal_isa.h"

static const pal_insn_spec_t g_isa_specs[PAL_NUM_OPCODES] = {
    { PAL_OP_NOOP,       0,  0, 1, 1, {0, 0, 0}, "NOOP" },
    { PAL_OP_SENSE,      0,  3, 1, 2, {0, 0, 0}, "SENSE" },
    { PAL_OP_MOVE,       0,  4, 2, 3, {0, 0, 0}, "MOVE" },
    { PAL_OP_GATHER,     0, 16, 1, 2, {0, 0, 0}, "GATHER" },
    { PAL_OP_METABOLIZE, 0, 16, 1, 2, {0, 0, 0}, "METABOLIZE" },
    { PAL_OP_REPRODUCE,  0,  1, 1, 5, {0, 0, 0}, "REPRODUCE" },
    { PAL_OP_MUTATE,     0,  2, 2, 4, {0, 0, 0}, "MUTATE" },
    { PAL_OP_SKIP_IF,    0,  3, 1, 1, {0, 0, 0}, "SKIP_IF" },
    { PAL_OP_WAIT,       0,  4, 0, 1, {0, 0, 0}, "WAIT" },
    { PAL_OP_HALT,       0,  1, 0, 1, {0, 0, 0}, "HALT" }
};

const pal_insn_spec_t *pal_isa_get_spec(uint8_t opcode) {
    if (opcode >= (uint8_t)PAL_NUM_OPCODES) {
        return NULL;
    }
    return &g_isa_specs[opcode];
}

pal_status_t pal_isa_validate_instruction(pal_instruction_t inst) {
    const pal_insn_spec_t *spec = pal_isa_get_spec(inst.opcode);
    if (spec == NULL) {
        return PAL_ERR_INVALID_OPCODE;
    }
    if (inst.operand < spec->min_operand || inst.operand > spec->max_operand) {
        return PAL_ERR_INVALID_OPERAND;
    }
    return PAL_OK;
}

bool pal_isa_instructions_equal(pal_instruction_t a, pal_instruction_t b) {
    return (a.opcode == b.opcode) && (a.operand == b.operand);
}
