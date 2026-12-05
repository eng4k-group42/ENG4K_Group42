/*
 * balancing.h
 *
 * Decides which of the 3 buck-boost channels should move charge, and which
 * way. Plain C, so it's unit tested on the laptop.
 *
 * Channel k sits between cell k and cell k+1 (0-based).
 */
#ifndef BALANCING_H
#define BALANCING_H

#include <stdbool.h>
#include "bms_config.h"

typedef enum {
    BAL_IDLE = 0,
    BAL_FORWARD,    /* energy from cell k to cell k+1 */
    BAL_REVERSE     /* energy from cell k+1 to cell k */
} bal_dir_t;

typedef struct {
    bal_dir_t dir[NUM_BALANCERS];
} balancer_t;

void balancer_init(balancer_t *b);

/*
 * Call at BALANCE_TICK_HZ.
 *   allowed       - from the safety state machine (false = everything idle)
 *   bypassed_cell - index of the bypassed cell, or -1
 *   pack_i        - pack current in A (NAN if no sensor fitted)
 */
void balancer_update(balancer_t *b, const float v_cells[NUM_CELLS],
                     bool allowed, int bypassed_cell, float pack_i);

/* True if cell i is on either end of an active channel (for telemetry). */
bool balancer_cell_active(const balancer_t *b, int cell);

#endif /* BALANCING_H */
