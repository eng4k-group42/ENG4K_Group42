/*
 * soh_features.h
 *
 * Works out the two ML inputs from a diagnostic discharge, the same way
 * extract_features.py does on the NASA data:
 *
 *   v_drop_window = V(100 s) - V(1000 s)   time measured from load-on
 *   temp_rise     = T(1000 s) - T(rest, just before load-on)
 *
 * Load-on is the first sample with I >= 1.5 A. The test only counts if the
 * pack rested for 10 minutes first and the current then stayed between
 * 1.8 and 2.2 A the whole time (REQ-ML-02). Any other discharge is ignored,
 * because the model has never seen anything else.
 *
 * The cells are in series, so one 2 A pack discharge gives features for
 * every cell at once.
 */
#ifndef SOH_FEATURES_H
#define SOH_FEATURES_H

#include <stdbool.h>
#include <stdint.h>
#include "bms_config.h"

typedef enum {
    SOH_TEST_WAITING_FOR_REST = 0,
    SOH_TEST_ARMED,      /* rested long enough; the next load-on starts a test */
    SOH_TEST_RUNNING,
    SOH_TEST_DONE        /* features ready; call soh_features_take() */
} soh_test_state_t;

typedef struct {
    soh_test_state_t state;
    uint32_t rest_samples;       /* samples in a row with the pack at rest */
    uint32_t ramp_samples;       /* samples between rest and load-on while ARMED */
    uint32_t run_samples;        /* samples since load-on (load-on itself is 0) */
    float t_rest[NUM_CELLS];     /* last temperature seen while resting */
    float v_100[NUM_CELLS];
    float v_1000[NUM_CELLS];
    float t_1000[NUM_CELLS];
    bool have_100;
    int bypassed_cell;
} soh_logger_t;

void soh_logger_init(soh_logger_t *lg);

/* Call once per control tick (BALANCE_TICK_HZ). */
void soh_logger_update(soh_logger_t *lg, const float v[NUM_CELLS],
                       const float t[NUM_CELLS], float pack_i, int bypassed_cell);

/* True while a test is running. Balancing must stay off then, because it
 * changes each cell's current and would spoil the features. */
bool soh_logger_busy(const soh_logger_t *lg);

/* If a test has finished, copy out the features (NAN for cells that can't be
 * scored), reset the logger and return true. */
bool soh_features_take(soh_logger_t *lg, float v_drop_window[NUM_CELLS],
                       float temp_rise[NUM_CELLS]);

#endif /* SOH_FEATURES_H */
