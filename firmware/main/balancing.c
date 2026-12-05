/*
 * balancing.c
 *
 * Hysteresis balancing between neighbouring cells (REQ-BAL-03).
 *
 * A channel starts when the voltage gap passes BALANCE_START_DV and stops
 * once the gap drops under BALANCE_STOP_DV. The stop test follows the
 * direction: a FORWARD channel stops as soon as cell k is no longer clearly
 * higher than cell k+1, even if a load step or ADC noise made the gap jump
 * straight past zero. That way a channel can never keep pushing charge the
 * wrong way after an overshoot.
 */
#include <math.h>
#include "balancing.h"

void balancer_init(balancer_t *b)
{
    for (int k = 0; k < NUM_BALANCERS; k++) {
        b->dir[k] = BAL_IDLE;
    }
}

void balancer_update(balancer_t *b, const float v_cells[NUM_CELLS],
                     bool allowed, int bypassed_cell, float pack_i)
{
    /* Under load, cell voltage includes I*R drop, so a higher-resistance
     * cell looks "empty" when it isn't. Only balance at low current. If
     * there's no current sensor yet (pack_i is NaN), allow it. */
    bool low_current = isnan(pack_i) || fabsf(pack_i) <= BALANCE_MAX_PACK_A;

    for (int k = 0; k < NUM_BALANCERS; k++) {
        bool touches_bypassed = (bypassed_cell == k) || (bypassed_cell == k + 1);
        float a = v_cells[k];
        float c = v_cells[k + 1];

        if (!allowed || !low_current || touches_bypassed || isnan(a) || isnan(c)) {
            b->dir[k] = BAL_IDLE;
            continue;
        }

        float dv = a - c;   /* > 0 means cell k is higher */

        switch (b->dir[k]) {
        case BAL_IDLE:
            if (dv > BALANCE_START_DV) {
                b->dir[k] = BAL_FORWARD;
            } else if (dv < -BALANCE_START_DV) {
                b->dir[k] = BAL_REVERSE;
            }
            break;
        case BAL_FORWARD:
            if (dv < BALANCE_STOP_DV) {
                b->dir[k] = BAL_IDLE;
            }
            break;
        case BAL_REVERSE:
            if (dv > -BALANCE_STOP_DV) {
                b->dir[k] = BAL_IDLE;
            }
            break;
        }
    }
}

bool balancer_cell_active(const balancer_t *b, int cell)
{
    bool left = (cell - 1 >= 0) && b->dir[cell - 1] != BAL_IDLE;
    bool right = (cell < NUM_BALANCERS) && b->dir[cell] != BAL_IDLE;
    return left || right;
}
