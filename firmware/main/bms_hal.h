/*
 * bms_hal.h
 *
 * Everything that touches ESP32 hardware goes through these functions. The
 * safety and balancing logic never calls ESP-IDF directly, which is what lets
 * it run in the laptop tests.
 */
#ifndef BMS_HAL_H
#define BMS_HAL_H

#include <stdbool.h>
#include "fault_state_machine.h"
#include "balancing.h"

/* Sets every output low (all switches and balancers off), then sets up the
 * ADC and PWM. Call once at boot, before any task starts. */
void hal_init(void);

/* Fills in cell voltages, temperatures and pack current. Anything not fitted,
 * unreadable or clipped comes back as NAN. Only the safety task calls this. */
void hal_read_inputs(bms_inputs_t *in);

/* Copies the inline/bypass commands to the GPIOs. Turns things OFF before
 * turning anything ON, so even the GPIO writes are break-before-make. */
void hal_apply_switches(const bms_t *bms);

/* Safety task only. While inhibited, every balancer enable is held low and
 * hal_apply_balancers() can't turn a channel on, whatever the control task
 * last decided. Turning inhibit on takes effect straight away. */
void hal_balancers_inhibit(bool inhibit);

/* Control task. Drives the 3 balancer channels (PWM + EN), unless inhibited. */
void hal_apply_balancers(const balancer_t *bal);

#endif /* BMS_HAL_H */
