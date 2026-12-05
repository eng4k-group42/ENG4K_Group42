/*
 * fault_state_machine.c
 *
 * Sense -> diagnose -> isolate -> reconfigure, once every 1 ms.
 *
 * Rules this file sticks to (REQ-SAFE-04, REQ-SAFE-05, REQ-BYP-01):
 *  - Every check runs on every tick, in every state. Being in 3S mode doesn't
 *    switch off protection for the three cells that are left.
 *  - A cell fault (UV, OV, OT) has to be seen on FAULT_DEBOUNCE_TICKS ticks
 *    in a row. Then that cell's inline switch opens, we wait
 *    BYPASS_DEADTIME_TICKS, and only then does its bypass switch close.
 *  - Overcurrent, a second cell fault, charging below 0 C, a sensor fault, or
 *    any request for inline + bypass on the same cell opens every switch and
 *    latches SHUTDOWN.
 *  - Faults latch. Only a reset clears them, so the pack can't flap between
 *    3S and 4S on a marginal reading.
 *
 * Timing at 1 kHz: the inline switch opens on the 3rd bad tick (3 ms after
 * the fault starts) and the bypass closes 2 ticks later (5 ms).
 */
#include <math.h>
#include <stddef.h>
#include "fault_state_machine.h"

static void all_switches_off(bms_t *bms)
{
    for (int i = 0; i < NUM_CELLS; i++) {
        bms->inline_on[i] = false;
        bms->bypass_on[i] = false;
    }
    bms->balancing_allowed = false;
}

static void enter_shutdown(bms_t *bms, bms_fault_t why)
{
    if (bms->pack_fault == FAULT_NONE) {
        bms->pack_fault = why;   /* keep the first reason, it's the useful one */
    }
    all_switches_off(bms);
    bms->pending_cell = -1;
    bms->state = BMS_STATE_SHUTDOWN;
}

static bool reading_bad(float x, float lo, float hi)
{
    return isnan(x) || x < lo || x > hi;   /* isnan first: NaN fails every comparison */
}

/* True if every reading for cell i could come from a real cell. */
static bool cell_plausible(const bms_inputs_t *in, int i)
{
    if (reading_bad(in->cell_v[i], V_PLAUSIBLE_MIN_V, V_PLAUSIBLE_MAX_V)) {
        return false;
    }
#if TEMP_SENSORS_FITTED
    if (reading_bad(in->cell_t[i], T_PLAUSIBLE_MIN_C, T_PLAUSIBLE_MAX_C)) {
        return false;
    }
#endif
    return true;
}

/* What's wrong with one cell right now, before debounce. Sensor problems are
 * checked first so a broken sensor is never mistaken for a real cell fault. */
static bms_fault_t check_cell(const bms_inputs_t *in, int i)
{
    if (!cell_plausible(in, i)) {
        return FAULT_SENSOR;
    }

    float v = in->cell_v[i];
    if (v < V_MIN_CELL_V) {
        return FAULT_UNDERVOLTAGE;
    }
    if (v > V_MAX_CELL_V) {
        return FAULT_OVERVOLTAGE;
    }
#if TEMP_SENSORS_FITTED
    float t = in->cell_t[i];
    if (t > T_MAX_CELL_C) {
        return FAULT_OVERTEMPERATURE;
    }
#if CURRENT_SENSOR_FITTED
    if (t < T_MIN_CHARGE_C && in->pack_i < -I_CHARGE_DETECT_A) {
        return FAULT_UNDERTEMP_CHARGE;
    }
#endif
#endif
    return FAULT_NONE;
}

void bms_init(bms_t *bms)
{
    all_switches_off(bms);   /* nothing closes until PRECHECK passes */
    bms->state = BMS_STATE_PRECHECK;
    bms->bypassed_cell = -1;
    bms->pending_cell = -1;
    bms->deadtime_count = 0;
    bms->pack_fault = FAULT_NONE;
    bms->precheck_count = 0;
    bms->oc_debounce = 0;
    bms->isense_debounce = 0;
    bms->tick = 0;
    for (int i = 0; i < NUM_CELLS; i++) {
        bms->cell_fault[i] = FAULT_NONE;
        bms->debounce[i] = 0;
    }
}

/* Counts one more bad tick and says whether the fault is now confirmed. */
static bool debounced(uint16_t *count, bool bad, uint16_t needed)
{
    if (!bad) {
        *count = 0;
        return false;
    }
    if (*count < UINT16_MAX) {
        (*count)++;
    }
    return *count >= needed;
}

bms_state_t bms_safety_tick(bms_t *bms, const bms_inputs_t *in)
{
    bms->tick++;

    if (bms->state == BMS_STATE_SHUTDOWN) {
        all_switches_off(bms);
        return bms->state;
    }

    /* ---- Startup: only close the string once every reading is plausible ----
     * This only asks "can we trust the sensors?". A real cell fault that's
     * already there at power-up (say one cell is hot) is caught by the normal
     * checks 3 ms after the string closes and handled with the usual bypass,
     * so a pack with one bad cell still comes up in 3S. */
    if (bms->state == BMS_STATE_PRECHECK) {
        bool all_ok = true;
        for (int i = 0; i < NUM_CELLS; i++) {
            if (!cell_plausible(in, i)) {
                all_ok = false;
            }
        }
#if CURRENT_SENSOR_FITTED
        if (isnan(in->pack_i) || fabsf(in->pack_i) > I_MAX_PACK_A) {
            all_ok = false;
        }
#endif
        bms->precheck_count = all_ok ? (uint16_t)(bms->precheck_count + 1) : 0;
        if (bms->precheck_count >= PRECHECK_GOOD_TICKS) {
            for (int i = 0; i < NUM_CELLS; i++) {
                bms->inline_on[i] = true;
            }
            bms->balancing_allowed = true;
            bms->state = BMS_STATE_NORMAL;
        }
        return bms->state;
    }

    /* ---- Pack checks ---- */
#if CURRENT_SENSOR_FITTED
    if (debounced(&bms->isense_debounce, isnan(in->pack_i), FAULT_DEBOUNCE_TICKS)) {
        enter_shutdown(bms, FAULT_SENSOR);
        return bms->state;
    }
    bool oc = !isnan(in->pack_i) && fabsf(in->pack_i) > I_MAX_PACK_A;
    if (debounced(&bms->oc_debounce, oc, OVERCURRENT_DEBOUNCE_TICKS)) {
        enter_shutdown(bms, FAULT_OVERCURRENT);
        return bms->state;
    }
#endif

    /* ---- Cell checks, every state, every tick ---- */
    for (int i = 0; i < NUM_CELLS; i++) {
        if (i == bms->bypassed_cell || i == bms->pending_cell) {
            continue;   /* already out of the string */
        }
        bms_fault_t f = check_cell(in, i);
        if (!debounced(&bms->debounce[i], f != FAULT_NONE, FAULT_DEBOUNCE_TICKS)) {
            continue;
        }

        bms->cell_fault[i] = f;

        if (f == FAULT_SENSOR || f == FAULT_UNDERTEMP_CHARGE) {
            /* We can't trust what we can't measure, and bypassing one cold
             * cell doesn't stop the others charging cold. Both stop the pack. */
            enter_shutdown(bms, f);
            return bms->state;
        }
        if (bms->bypassed_cell >= 0 || bms->pending_cell >= 0) {
            /* There's only one spare position. A second bad cell means stop. */
            enter_shutdown(bms, FAULT_SECOND_CELL);
            return bms->state;
        }

        bms->pending_cell = (int8_t)i;
        bms->balancing_allowed = false;   /* converters off before we touch the string */
        bms->state = BMS_STATE_FAULT_DETECTED;
        /* No break: if another cell is confirmed bad on this same tick, the
         * check above catches it and shuts down. */
    }

    /* ---- State actions ---- */
    switch (bms->state) {
    case BMS_STATE_NORMAL:
        bms->balancing_allowed = true;
        break;

    case BMS_STATE_FAULT_DETECTED:
        /* Break: open the series switch first */
        bms->inline_on[bms->pending_cell] = false;
        bms->deadtime_count = 0;
        bms->state = BMS_STATE_ISOLATING;
        break;

    case BMS_STATE_ISOLATING:
        /* Make: close the bypass only once the dead time has passed */
        if (++bms->deadtime_count >= BYPASS_DEADTIME_TICKS) {
            bms->bypass_on[bms->pending_cell] = true;
            bms->bypassed_cell = bms->pending_cell;
            bms->pending_cell = -1;
            bms->state = BMS_STATE_DEGRADED_3S;
        }
        break;

    case BMS_STATE_DEGRADED_3S:
        /* Balancing carries on between the healthy cells. balancing.c keeps
         * the two channels next to the bypassed cell switched off. */
        bms->balancing_allowed = true;
        break;

    default:
        break;
    }

    /* ---- Last line of defence: never inline and bypass on the same cell ---- */
    for (int i = 0; i < NUM_CELLS; i++) {
        if (bms->inline_on[i] && bms->bypass_on[i]) {
            enter_shutdown(bms, FAULT_INTERLOCK);
            break;
        }
    }

    return bms->state;
}

const char *bms_fault_name(bms_fault_t f)
{
    switch (f) {
    case FAULT_UNDERVOLTAGE:     return "UNDERVOLTAGE";
    case FAULT_OVERVOLTAGE:      return "OVERVOLTAGE";
    case FAULT_OVERTEMPERATURE:  return "OVERTEMPERATURE";
    case FAULT_UNDERTEMP_CHARGE: return "UNDERTEMP_CHARGE";
    case FAULT_OVERCURRENT:      return "OVERCURRENT";
    case FAULT_SENSOR:           return "SENSOR";
    case FAULT_SECOND_CELL:      return "SECOND_CELL";
    case FAULT_INTERLOCK:        return "INTERLOCK";
    default:                     return NULL;
    }
}
