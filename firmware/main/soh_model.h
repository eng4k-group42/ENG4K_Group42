/*
 * soh_model.h
 *
 * C-callable wrapper around the TFLite Micro SoH model. The model itself is
 * C++, so main.c talks to it only through these two functions.
 */
#ifndef SOH_MODEL_H
#define SOH_MODEL_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Loads the model and sets up the tensor arena. Call once at boot. */
bool soh_model_init(void);

/* Inputs are raw physical values straight from soh_features.c:
 *   v_drop_window in volts, temp_rise in deg C.
 * Returns SoH in percent (0 to 100), or NAN if the inputs or the model
 * aren't usable. */
float soh_model_predict(float v_drop_window, float temp_rise);

#ifdef __cplusplus
}
#endif

#endif /* SOH_MODEL_H */
