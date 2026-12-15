# PALIMPSEST — M2.0.0 C99 Data Structures & Memory Layout

## 1. Critical Distinction: Modeled Python Byte Budget vs Physical C99 Footprint

In M1.2 / M1.2.2, `MemoryAccountant` tracks **hypothetical model byte weights** (`512 B` reserve + `64 B/living org` + `4 B/instruction` + `24 B/cumulative lineage node` vs `8,192 B` `EXPERIMENTAL` cap) purely to inject controlled scarcity pressure. Those weights **do not** equal `sizeof(...)` of C99 runtime structs on RV32 or x86_64. The C runtime MUST compute `MemoryAccountant` using explicit modeled weights separately from physical static SRAM buffers (`sizeof(pal_sim_t)`).

---

## 2. Default Compile-Time Limits (`pal_limits.h`)

Chosen to encompass all M1.1 / M1.2 / M1.2.2 configurations (`10x10` grid, `max_population=64`, `max_genome_length=64`) with safe static headroom:

| Macro | Baseline Value | Derived From Python Reference | Notes |
| --- | ---: | --- | --- |
| `PAL_MAX_GRID_W` | `16` | `EnvironmentConfig.width` (`8` / `10`) | Max supported width; actual `w <= 16` |
| `PAL_MAX_GRID_H` | `16` | `EnvironmentConfig.height` (`8` / `10`) | Max supported height; `PAL_MAX_GRID_CELLS = 256` |
| `PAL_MAX_CELL_CAPACITY` | `8` | `EnvironmentConfig.cell_capacity` (`3`) | Fixed array of occupant slot indices per cell |
| `PAL_MAX_POPULATION` | `128` | `EnvironmentConfig.max_population` (`64`) | Simultaneous living organism slots (`uint16_t` index) |
| `PAL_MAX_GENOME_LEN` | `64` | `DEFAULT_MAX_GENOME_LENGTH` (`64`) | Max instructions per organism |
| `PAL_MAX_INSNS_PER_TICK` | `32` | `InterpreterConfig.max_instructions_per_tick` (`16`) | Loop bound upper limit |
| `PAL_MAX_LINEAGE_NODES` | `2048` | ~`216` max in 120 ticks (`seed=20261215`) | Cumulative organism cap per run |
| `PAL_MAX_ENERGY_VAL` | `1000000` | Unbounded `int` clamped to `max_energy` (`60`/`64`) | Prevents signed 32-bit overflow |
| `PAL_NUM_OPCODES` | `10` | `Opcode.NOOP (0) .. Opcode.HALT (9)` | Fixed ISA size |
| `PAL_NUM_REPRO_FAIL_REASONS` | `7` | `dead, already_repro, low_energy, low_age, max_pop, cell_full, memory_budget` | Fixed histogram array |

---

## 3. C99 Data Structure Definitions & Byte Footprints

Target alignment reference below computes exact sizes for **32-bit RV32 (`ILP32`, 4-byte max scalar alignment)** (`dabao-sdk` target) and notes **64-bit host (`LP64`)** differences where relevant. All structures use `<stdint.h>`, `<stdbool.h>`, `<stddef.h>`.

### 3.1 PRNG State (`pal_prng_t`)

```c
typedef struct {
    uint64_t state;  /* 8 B @ offset 0 */
    uint64_t inc;    /* 8 B @ offset 8 (odd increment for full 2^64 period) */
} pal_prng_t;        /* sizeof = 16 B, alignof = 8 B */
```

### 3.2 Instruction (`pal_instruction_t`) & Genome (`pal_genome_t`)

```c
typedef struct {
    uint8_t opcode;   /* 1 B @ offset 0 (0..9) */
    int8_t  operand;  /* 1 B @ offset 1 (0..16 fits cleanly in int8_t) */
} pal_instruction_t;  /* sizeof = 2 B, alignof = 1 B */

typedef struct {
    uint16_t length;                            /* 2 B @ offset 0 (1..PAL_MAX_GENOME_LEN) */
    pal_instruction_t code[PAL_MAX_GENOME_LEN]; /* 128 B @ offset 2 (64 * 2 B, zero padding) */
} pal_genome_t;                                 /* sizeof = 130 B, alignof = 2 B */
```
*(Zero trailing padding since `130` is a multiple of `alignof = 2 B`.)*

### 3.3 Living Organism Slot (`pal_organism_t`)

Active organism pool and active genome pool are kept in **separate parallel slot arrays** (`organisms[PAL_MAX_POPULATION]` and `genomes[PAL_MAX_POPULATION]`) indexed by slot `0..PAL_MAX_POPULATION-1`, avoiding bloating active state structs when passing pointers or inspecting metadata:

```c
typedef struct {
    int32_t  organism_id;            /* 4 B @ 0  (1-based unique ID; 0 = free slot) */
    int32_t  parent_id;              /* 4 B @ 4  (0 = founder / None) */
    int32_t  energy;                 /* 4 B @ 8  */
    int32_t  max_energy;             /* 4 B @ 12 */
    int32_t  stored_resources;       /* 4 B @ 16 */
    int32_t  r_sense;                /* 4 B @ 20 */
    uint32_t age;                    /* 4 B @ 24 */
    uint32_t max_lifespan;           /* 4 B @ 28 */
    uint32_t birth_tick;             /* 4 B @ 32 */
    uint32_t death_tick;             /* 4 B @ 36 */
    uint32_t execution_count;        /* 4 B @ 40 */
    uint32_t virtual_cost_total;     /* 4 B @ 44 */
    uint32_t generation;             /* 4 B @ 48 */
    uint32_t reproduction_count;     /* 4 B @ 52 */
    uint32_t reproduction_attempts;  /* 4 B @ 56 */
    uint32_t reproduction_failures;  /* 4 B @ 60 */
    uint32_t mutation_count;         /* 4 B @ 64 */
    uint16_t grid_x;                 /* 2 B @ 68 */
    uint16_t grid_y;                 /* 2 B @ 70 */
    uint16_t pc;                     /* 2 B @ 72 */
    uint16_t genome_slot;            /* 2 B @ 74 (index into genomes[]) */
    uint8_t  alive;                  /* 1 B @ 76 */
    uint8_t  permanently_halted;     /* 1 B @ 77 */
    uint8_t  reproduced_this_tick;   /* 1 B @ 78 */
    uint8_t  death_cause;            /* 1 B @ 79 (pal_death_cause_t) */
} pal_organism_t;                    /* sizeof = 80 B, alignof = 4 B (0 padding bytes!) */
```

### 3.4 Spatial Cell (`pal_cell_t`) & Environment (`pal_environment_t`)

```c
typedef struct {
    uint16_t width;
    uint16_t height;
    int32_t  initial_cell_resources;
    int32_t  initial_resource_jitter;
    int32_t  max_cell_resources;
    int32_t  replenish_rate;
    uint16_t cell_capacity;
    uint16_t max_population;
    int32_t  max_gather_per_op;
    int32_t  max_cargo_resources;
    int32_t  energy_per_resource;
    uint8_t  toroidal;
    uint8_t  _pad[3];
} pal_env_config_t; /* sizeof = 40 B, alignof = 4 B */

typedef struct {
    int32_t  resources;                            /* 4 B */
    int32_t  occupant_ids[PAL_MAX_CELL_CAPACITY];  /* 32 B (8 * 4 B) */
    uint16_t occupant_slots[PAL_MAX_CELL_CAPACITY];/* 16 B (8 * 2 B) for O(1) slot lookup */
    uint8_t  occupant_count;                       /* 1 B */
    uint8_t  _pad[3];                              /* 3 B align to 4 */
} pal_cell_t;                                      /* sizeof = 56 B, alignof = 4 B */

typedef struct {
    pal_env_config_t config;                                       /* 40 B */
    pal_cell_t       cells[PAL_MAX_GRID_W * PAL_MAX_GRID_H];       /* 256 * 56 = 14,336 B */
    uint64_t         total_resources_consumed;                     /* 8 B */
    uint64_t         total_resources_replenished;                  /* 8 B */
} pal_environment_t; /* sizeof = 14,392 B (alignof = 8 B; 40 is 8-byte aligned) */
```

### 3.5 Lineage Archive (`pal_lineage_node_t` & `pal_lineage_tracker_t`)

Replaces Python's dynamic `children_ids: list[int]` with fixed intrusive sibling indices (`0` = null sentinel, since IDs are `>= 1`!):

```c
typedef struct {
    int32_t  organism_id;            /* 4 B @ 0 */
    int32_t  parent_id;              /* 4 B @ 4  (0 = founder) */
    int32_t  founder_id;             /* 4 B @ 8  */
    int32_t  first_child_id;         /* 4 B @ 12 (0 = none) */
    int32_t  last_child_id;          /* 4 B @ 16 (O(1) tail insert) */
    int32_t  next_sibling_id;        /* 4 B @ 20 (0 = none) */
    uint32_t generation;             /* 4 B @ 24 */
    uint32_t birth_tick;             /* 4 B @ 28 */
    uint32_t death_tick;             /* 4 B @ 32 */
    uint16_t initial_genome_length;  /* 2 B @ 36 */
    uint16_t inherited_mutations;    /* 2 B @ 38 */
    uint8_t  alive;                  /* 1 B @ 40 */
    uint8_t  death_cause;            /* 1 B @ 41 */
    uint8_t  _pad[2];                /* 2 B @ 42 */
} pal_lineage_node_t;                /* sizeof = 44 B, alignof = 4 B */

typedef struct {
    pal_lineage_node_t nodes[PAL_MAX_LINEAGE_NODES]; /* 2048 * 44 = 90,112 B */
    uint32_t           count;                        /* 4 B */
    uint32_t           max_depth;                    /* 4 B */
} pal_lineage_tracker_t; /* sizeof = 90,120 B, alignof = 4 B */
```

### 3.6 Modeled Memory Accountant (`pal_memory_budget_config_t`, `pal_memory_accountant_t`)

```c
typedef struct {
    uint32_t total_budget_bytes;       /* 0 = unbounded (unless has_budget_limit != 0) */
    uint32_t organism_struct_bytes;    /* Modeled weight: 64 */
    uint32_t instruction_bytes;        /* Modeled weight: 4 */
    uint32_t lineage_node_bytes;       /* Modeled weight: 24 */
    uint32_t runtime_overhead_bytes;   /* Modeled weight: 512 */
    uint32_t device_sram_ref_bytes;    /* Upper bound ref: 2097152 (DOCUMENTED) */
    uint8_t  has_budget_limit;         /* 0 = None (Experiment A/C/E), 1 = enforce */
    uint8_t  _pad[3];
} pal_memory_budget_config_t; /* sizeof = 28 B */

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
} pal_memory_snapshot_t; /* sizeof = 32 B */

typedef struct {
    pal_memory_budget_config_t config;              /* 28 B */
    uint32_t                   allocation_failures; /* 4 B */
} pal_memory_accountant_t; /* sizeof = 32 B */
```

### 3.7 Execution Cost Profile, Execution Result & Tick Metrics

```c
typedef struct {
    uint32_t op_virtual_costs[PAL_NUM_OPCODES]; /* 40 B */
    uint32_t virtual_budget_per_tick;           /* 0 if unlimited */
    uint8_t  has_virtual_budget;                /* 1 B */
    uint8_t  _pad[3];                           /* 3 B */
} pal_exec_profile_t; /* sizeof = 48 B */

typedef struct {
    uint32_t instructions_attempted;
    uint32_t instructions_executed;
    uint32_t instructions_blocked_by_budget;
    uint32_t instructions_rejected_by_energy;
    uint32_t virtual_cost;
    uint32_t instruction_counts[PAL_NUM_OPCODES];
    uint32_t throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t energy_rejected_instruction_counts[PAL_NUM_OPCODES];
    uint32_t repro_failures_by_reason[PAL_NUM_REPRO_FAIL_REASONS];
    int32_t  spawned_child_slot;     /* -1 if none spawned; max 1 child per tick */
    uint8_t  throttled_by_budget;
    uint8_t  _pad[3];
} pal_exec_result_t; /* sizeof = 176 B */

typedef struct {
    uint32_t tick;
    uint32_t population;
    uint32_t births;
    uint32_t deaths;
    uint32_t deaths_by_energy;
    uint32_t deaths_by_lifespan;
    uint32_t genome_length_min;
    uint32_t genome_length_max;
    uint32_t unique_genomes;
    uint32_t max_generation_living;
    uint32_t max_lineage_depth;
    uint32_t instruction_counts[PAL_NUM_OPCODES];
    uint32_t throttled_instruction_counts[PAL_NUM_OPCODES];
    uint32_t energy_rejected_instruction_counts[PAL_NUM_OPCODES];
    uint32_t repro_failures_by_reason[PAL_NUM_REPRO_FAIL_REASONS];
    uint32_t repro_attempts_tick;
    uint32_t repro_successes_tick;
    uint32_t instructions_attempted_tick;
    uint32_t instructions_executed_tick;
    uint32_t instructions_blocked_by_budget_tick;
    uint32_t instructions_rejected_by_energy_tick;
    uint32_t total_virtual_execution_cost;
    uint64_t cumulative_virtual_execution_cost;
    uint32_t resources_consumed_tick;
    uint32_t resources_replenished_tick;
    uint32_t total_env_resources;
    uint32_t memory_used_bytes;
    uint32_t peak_memory_used_bytes_tick;
    uint32_t memory_allocation_failures_cumulative;
    uint32_t execution_budget_throttles_tick;
    double   mean_energy;
    double   median_energy;
    double   mean_genome_length;
    double   shannon_diversity;
    double   execution_budget_utilization;
    double   mean_virtual_cost_per_organism;
} pal_tick_metrics_t; /* sizeof ~ 296 B (alignof = 8 B) */
```

### 3.8 Simulation Configuration (`pal_sim_config_t`) & Arena Root (`pal_sim_t`)

```c
typedef struct {
    uint64_t                   seed;
    uint32_t                   ticks;
    uint16_t                   initial_population;
    int32_t                    initial_energy;
    int32_t                    max_energy;
    uint32_t                   max_lifespan;
    uint8_t                    stop_on_extinction;
    uint16_t                   max_instructions_per_tick;
    int32_t                    basal_metabolic_cost;
    uint16_t                   min_genome_length;
    uint16_t                   max_genome_length;
    int32_t                    repro_energy_threshold;
    int32_t                    repro_energy_cost;
    int32_t                    offspring_initial_energy;
    uint32_t                   min_reproduction_age;
    uint32_t                   mutation_rate_q0_32;  /* Fixed-point floor(p * 2^32) or scaled ppm */
    pal_env_config_t           env;
    pal_memory_budget_config_t memory_budget;
    pal_exec_profile_t         exec_profile;
} pal_sim_config_t; /* sizeof ~ 168 B */
```

---

## 4. Arena-Separated SRAM Memory Budget (`pal_sim_t` Footprint)

Separating the 6 required runtime domains cleanly inside `pal_sim_t` (with baseline compile-time limits `POP=128`, `GENOME=64`, `CELLS=256`, `LINEAGE=2048`):

| Memory Domain | C Field / Storage | Estimated Size (RV32 / ILP32) | Notes |
| --- | --- | ---: | --- |
| **1. Active organism state** | `pal_organism_t organisms[128]` + `uint16_t living_slots[128]` + `turn_order[128]` + `new_children[128]` + `free_slots[128]` | `128*80 + 4*(128*2) = 11,264 B` | Slots reused on organism death |
| **2. Genome storage** | `pal_genome_t genomes[128]` | `128 * 130 = 16,640 B` | Reclaimed when organism slot dies; mutated child uses scratch stack buffer before slot commit |
| **3. Lineage archive** | `pal_lineage_tracker_t` (`2048 * 44 + 8`) | `90,120 B` (~`88.0 KiB`) | Append-only per simulation; scales linearly (`44 B/node`) |
| **4. Environment state** | `pal_environment_t` (`256 * 56 + 56`) | `14,392 B` (~`14.1 KiB`) | `16x16` cells max, 8 occupants/cell max |
| **5. Metrics & telemetry** | `pal_tick_metrics_t last_tick` + cumulative counters + `pal_memory_accountant_t` | `~512 B` | Streamed per tick (no 120-tick history array required on-device) |
| **6. Stack & temporary scratch** | Call frames + temporary `pal_genome_t child_buf` (`130 B`) + `pal_exec_result_t` (`176 B`) | `~1,024 B` peak call stack | Well within Dabao `8,192 B` documented `_stack_size` |
| **Total Static Runtime Footprint** | Single `pal_sim_t` + stack | **`~133,952 B` (~`130.8 KiB`)** | **`6.39%`** of Dabao's documented `2,097,152 B` SRAM |

*(If sized down to `PAL_MAX_POPULATION=64`, `PAL_MAX_GRID_CELLS=100`, `PAL_MAX_LINEAGE_NODES=512` for M1.2 baseline sweeps, total runtime drops to **`~41.9 KiB`** — **2.0%** of Dabao SRAM!)*

---

## 5. Alignment & Padding Notes

1. `pal_instruction_t` is `2 B` (`uint8_t`, `int8_t`); placing `uint16_t length` immediately before `code[PAL_MAX_GENOME_LEN]` makes `pal_genome_t` `130 B` with zero internal padding. When storing `pal_genome_t` in an array, `alignof(pal_genome_t) == 2`, so every element sits at an even address.
2. `pal_organism_t` orders `int32_t/uint32_t` fields first (`0..67`), `uint16_t` next (`68..75`), and `uint8_t` last (`76..79`), eliminating all compiler padding on both 32-bit RV32 and 64-bit x86_64!
3. If using `LP64` 64-bit hosts, `double`/`uint64_t` fields retain `8 B` alignment cleanly when grouped or paired; no pointers are persisted inside any organism, genome, cell, or lineage node (indices/IDs only), guaranteeing identical behavior across ILP32 and LP64.
