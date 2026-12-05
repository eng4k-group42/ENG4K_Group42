/*
 * fault_state_machine.h
 *
 * The safety core. Plain C with no ESP-IDF calls, so the same file builds on
 * a laptop for the unit tests and on the ESP32-S3.
 *
 * The ML model never touches anything in here. Shutdown and bypass decisions
 * come only from fixed thresholds (REQ-SAFE-03).
 */
#ifndef FAULT_STATE_MACHINE_H
#define FAULT_STATE_MACHINE_H

#include <stdbool.h>
#include <stdint.h>
#include "bms_config.h"

typedef enum {
    BMS_STATE_PRECHECK = 0,     /* all switches open, waiting for clean readings */
    BMS_STATE_NORMAL,           /* 4S, every inline switch closed */
    BMS_STATE_FAULT_DETECTED,   /* a cell fault was confirmed; its inline switch opens now */
    BMS_STATE_ISOLATING,        /* inline is open, waiting out the dead time */
    BMS_STATE_DEGRADED_3S,      /* bad cell bypassed, running on the other 3 */
    BMS_STATE_SHUTDOWN          /* everything open, latched until reset */
} bms_state_t;

typedef enum {
    FAULT_NONE = 0,
    FAULT_UNDERVOLTAGE,
    FAULT_OVERVOLTAGE,
    FAULT_OVERTEMPERATURE,
    FAULT_UNDERTEMP_CHARGE,
    FAULT_OVERCURRENT,
    FAULT_SENSOR,               /* reading is NaN or physically impossible */
    FAULT_SECOND_CELL,          /* a second cell failed while already in 3S */
    FAULT_INTERLOCK             /* logic asked for inline + bypass together (a bug) */
} bms_fault_t;

/* What the sensors say this tick. Use NAN for anything not fitted. */
typedef struct {
    float cell_v[NUM_CELLS];
    float cell_t[NUM_CELLS];
    float pack_i;               /* + = discharge, - = charge */
} bms_inputs_t;

typedef struct {
    bms_state_t state;

    /* Switch commands. The HAL copies these to the GPIOs after every tick. */
    bool inline_on[NUM_CELLS];
    bool bypass_on[NUM_CELLS];
    bool balancing_allowed;

    int8_t bypassed_cell;               /* 0-based, -1 if none */
    int8_t pending_cell;                /* cell being isolated, -1 if none */
    uint16_t deadtime_count;

    bms_fault_t cell_fault[NUM_CELLS];  /* latched fault per cell */
    bms_fault_t pack_fault;             /* latched pack-level fault (why we shut down) */

    uint16_t precheck_count;            /* clean ticks in a row during PRECHECK */
    uint16_t debounce[NUM_CELLS];       /* bad ticks in a row, per cell */
    uint16_t oc_debounce;               /* overcurrent ticks in a row */
    uint16_t isense_debounce;           /* unreadable current sensor ticks in a row */
    uint32_t tick;
} bms_t;

void bms_init(bms_t *bms);

/* Call once per safety tick (1 kHz). Returns the new state. */
bms_state_t bms_safety_tick(bms_t *bms, const bms_inputs_t *in);

/* Short names for telemetry, e.g. "OVERTEMPERATURE". NULL for FAULT_NONE. */
const char *bms_fault_name(bms_fault_t f);

#endif /* FAULT_STATE_MACHINE_H */
