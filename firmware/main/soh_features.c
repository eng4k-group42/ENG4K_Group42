/*
 * soh_features.c
 *
 * Time is counted in whole samples at BALANCE_TICK_HZ, so 100 s is exactly
 * sample 1000 and 1000 s is exactly sample 10000. Adding 0.1 s floats ten
 * thousand times drifts by a sample or so, and counting avoids that.
 */
#include <math.h>
#include "soh_features.h"

#define S_TO_SAMPLES(s) ((uint32_t)(s) * (uint32_t)BALANCE_TICK_HZ)

static void clear_test(soh_logger_t *lg)
{
    lg->run_samples = 0;
    lg->have_100 = false;
    for (int i = 0; i < NUM_CELLS; i++) {
        lg->v_100[i] = NAN;
        lg->v_1000[i] = NAN;
        lg->t_1000[i] = NAN;
    }
}

static void start_over(soh_logger_t *lg)
{
    lg->state = SOH_TEST_WAITING_FOR_REST;
    lg->rest_samples = 0;
    lg->ramp_samples = 0;
}

void soh_logger_init(soh_logger_t *lg)
{
    start_over(lg);
    lg->bypassed_cell = -1;
    for (int i = 0; i < NUM_CELLS; i++) {
        lg->t_rest[i] = NAN;
    }
    clear_test(lg);
}

void soh_logger_update(soh_logger_t *lg, const float v[NUM_CELLS],
                       const float t[NUM_CELLS], float pack_i, int bypassed_cell)
{
    if (lg->state == SOH_TEST_DONE) {
        return;   /* hold the result until soh_features_take() */
    }
    if (isnan(pack_i)) {
        start_over(lg);   /* no current sensor, no test */
        return;
    }

    float i_abs = fabsf(pack_i);

    if (lg->state != SOH_TEST_RUNNING) {
        if (i_abs <= SOH_REST_I_MAX_A) {
            lg->ramp_samples = 0;
            if (lg->rest_samples < UINT32_MAX) {
                lg->rest_samples++;
            }
            for (int c = 0; c < NUM_CELLS; c++) {
                lg->t_rest[c] = t[c];
            }
            if (lg->rest_samples >= S_TO_SAMPLES(SOH_REST_MIN_S)) {
                lg->state = SOH_TEST_ARMED;
            }
        } else if (lg->state == SOH_TEST_ARMED && pack_i >= SOH_LOAD_ON_A) {
            /* A discharge just started after a proper rest. This sample is load-on. */
            clear_test(lg);
            lg->bypassed_cell = bypassed_cell;
            lg->state = SOH_TEST_RUNNING;
        } else if (lg->state == SOH_TEST_ARMED && pack_i > 0.0f &&
                   ++lg->ramp_samples <= S_TO_SAMPLES(SOH_RAMP_MAX_S)) {
            /* The load is still ramping up. Give it a moment before giving up. */
        } else {
            start_over(lg);
        }
        return;
    }

    /* ---- RUNNING ---- */
    lg->run_samples++;

    bool current_ok = pack_i >= SOH_TEST_I_MIN_A && pack_i <= SOH_TEST_I_MAX_A;
    bool settling = lg->run_samples <= S_TO_SAMPLES(SOH_SETTLE_S);
    if ((!settling && !current_ok) || bypassed_cell != lg->bypassed_cell) {
        /* Not a clean 2 A test any more, or a cell got bypassed mid-test. Drop it. */
        start_over(lg);
        return;
    }

    if (!lg->have_100 && lg->run_samples >= S_TO_SAMPLES(SOH_T_WINDOW_START_S)) {
        for (int c = 0; c < NUM_CELLS; c++) {
            lg->v_100[c] = v[c];
        }
        lg->have_100 = true;
    }

    if (lg->run_samples >= S_TO_SAMPLES(SOH_T_WINDOW_END_S)) {
        for (int c = 0; c < NUM_CELLS; c++) {
            lg->v_1000[c] = v[c];
            lg->t_1000[c] = t[c];
        }
        lg->state = SOH_TEST_DONE;
    }
}

bool soh_logger_busy(const soh_logger_t *lg)
{
    return lg->state == SOH_TEST_RUNNING;
}

bool soh_features_take(soh_logger_t *lg, float v_drop_window[NUM_CELLS],
                       float temp_rise[NUM_CELLS])
{
    if (lg->state != SOH_TEST_DONE) {
        return false;
    }
    for (int c = 0; c < NUM_CELLS; c++) {
        if (c == lg->bypassed_cell) {
            /* A bypassed cell carries no current, so its numbers mean nothing */
            v_drop_window[c] = NAN;
            temp_rise[c] = NAN;
        } else {
            v_drop_window[c] = lg->v_100[c] - lg->v_1000[c];
            temp_rise[c] = lg->t_1000[c] - lg->t_rest[c];   /* NaN until the NTCs exist */
        }
    }
    start_over(lg);
    return true;
}
