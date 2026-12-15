#ifndef PALIMPSEST_PAL_LIMITS_H
#define PALIMPSEST_PAL_LIMITS_H

#include <stdint.h>

/*
 * Compile-time capacity bounds matching M2.0.0 runtime architecture and M1.2.2 defaults.
 * All structures sized deterministically without dynamic heap allocation.
 */

#define PAL_MAX_GRID_W            16U
#define PAL_MAX_GRID_H            16U
#define PAL_MAX_GRID_CELLS        (PAL_MAX_GRID_W * PAL_MAX_GRID_H)
#define PAL_MAX_CELL_CAPACITY     8U

#define PAL_MAX_POPULATION        128U
#define PAL_MIN_GENOME_LEN        1U
#define PAL_MAX_GENOME_LEN        64U
#define PAL_MAX_INSNS_PER_TICK    32U
#define PAL_MAX_LINEAGE_NODES     2048U

#define PAL_MAX_ENERGY_VAL        INT32_C(1000000)
#define PAL_NUM_OPCODES           10U
#define PAL_NUM_REPRO_FAIL_REASONS 7U

/* Documented Baochip-1x/Dabao SRAM physical upper bound (dabao-sdk/bao1x.ld: 0x200000). */
#define PAL_DEVICE_SRAM_REF_BYTES UINT32_C(2097152)

/* Explicit invalid / sentinel identifiers. */
#define PAL_INVALID_ORGANISM_ID   INT32_C(0)
#define PAL_NO_PARENT_ID          INT32_C(0)
#define PAL_INVALID_SLOT          UINT16_C(0xFFFF)
#define PAL_INVALID_INDEX         UINT32_C(0xFFFFFFFF)

#endif /* PALIMPSEST_PAL_LIMITS_H */
