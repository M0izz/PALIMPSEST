#ifndef PALIMPSEST_PAL_ISA_H
#define PALIMPSEST_PAL_ISA_H

#include "pal_limits.h"
#include "pal_types.h"

/*
 * Bounded, fixed-width virtual ISA matching src/palimpsest/instruction_set.py.
 */
typedef enum {
    PAL_OP_NOOP = 0,
    PAL_OP_SENSE = 1,
    PAL_OP_MOVE = 2,
    PAL_OP_GATHER = 3,
    PAL_OP_METABOLIZE = 4,
    PAL_OP_REPRODUCE = 5,
    PAL_OP_MUTATE = 6,
    PAL_OP_SKIP_IF = 7,
    PAL_OP_WAIT = 8,
    PAL_OP_HALT = 9
} pal_opcode_t;

typedef struct {
    uint8_t opcode;
    int8_t  operand;
} pal_instruction_t;

typedef struct {
    uint8_t     opcode;
    int8_t      min_operand;
    int8_t      max_operand;
    uint8_t     energy_cost;
    uint8_t     virtual_cost;
    uint8_t     _pad[3];
    const char *name;
} pal_insn_spec_t;

const pal_insn_spec_t *pal_isa_get_spec(uint8_t opcode);
pal_status_t pal_isa_validate_instruction(pal_instruction_t inst);
bool pal_isa_instructions_equal(pal_instruction_t a, pal_instruction_t b);

#endif /* PALIMPSEST_PAL_ISA_H */
