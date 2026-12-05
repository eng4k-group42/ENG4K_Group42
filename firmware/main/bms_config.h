/*
 * bms_config.h
 *
 * Every limit, timing value and calibration number the firmware uses is in
 * this file, so a reviewer can check them in one place and nobody has to dig
 * through the code to change a threshold.
 *
 * Current sign: positive pack current means the pack is discharging and
 * negative means it is charging. The dashboard contract still says "TBD"
 * for this, so tell the SE team this is the convention we picked.
 */
#ifndef BMS_CONFIG_H
#define BMS_CONFIG_H

#define NUM_CELLS     4
#define NUM_BALANCERS 3   /* one buck-boost channel between each pair of neighbours */

/* ---- Protection limits (per cell unless noted) ---- */
#define V_MIN_CELL_V          2.50f   /* undervoltage */
#define V_MAX_CELL_V          4.25f   /* overvoltage */
#define T_MAX_CELL_C          55.0f   /* over-temperature */
#define T_MIN_CHARGE_C        0.0f    /* no charging below this (lithium plating) */
#define I_MAX_PACK_A          6.00f   /* overcurrent, checked in both directions */

/* Current more negative than this counts as "charging" for the cold-charge
 * rule. The small dead band keeps sensor offset from tripping it at rest. */
#define I_CHARGE_DETECT_A     0.05f

/* Readings outside these ranges come from a broken wire, a dead sensor or a
 * failed ADC read, never from a real cell. They count as sensor faults, and
 * a sensor fault shuts the pack down (REQ-SAFE-05). */
#define V_PLAUSIBLE_MIN_V     0.50f
#define V_PLAUSIBLE_MAX_V     5.00f
#define T_PLAUSIBLE_MIN_C    -30.0f
#define T_PLAUSIBLE_MAX_C     120.0f

/* ---- Timing ---- */
#define SAFETY_TICK_HZ        1000    /* safety state machine rate (1 ms tick) */
#define BALANCE_TICK_HZ       10      /* balancing + SoH feature logger rate */
#define TELEMETRY_PERIOD_MS   250     /* 4 frames per second, per the dashboard contract */

/* PRECHECK closes the string only after this many clean ticks in a row.
 * 10 ticks = 10 ms, so every sensor has been read cleanly ten times. */
#define PRECHECK_GOOD_TICKS   10

/* A fault has to show up on this many safety ticks in a row before we act,
 * so one noisy ADC sample can't bypass a healthy cell. 3 ticks = 3 ms. */
#define FAULT_DEBOUNCE_TICKS  3

/* Overcurrent gets a shorter debounce because it does damage fastest.
 * 2 ticks = 2 ms. A hardware comparator on the INA240 output would react
 * faster still, and is worth raising with the EE team. */
#define OVERCURRENT_DEBOUNCE_TICKS 2

/* Gap between opening the inline (series) switch and closing the bypass
 * switch, i.e. the break-before-make dead time. 2 ms should be far longer
 * than the VOM1271T needs to turn off, but nobody has measured it yet. Put
 * a scope on the gate during bring-up, then set this to the measured
 * turn-off time plus 50 % (REQ-BYP-01). */
#define BYPASS_DEADTIME_TICKS 2

/* ---- Balancing ---- */
#define BALANCE_START_DV      0.030f  /* start moving charge when neighbours differ by 30 mV */
#define BALANCE_STOP_DV       0.015f  /* stop once the gap is back under 15 mV */
#define BALANCE_MAX_PACK_A    1.00f   /* only balance below this pack current, because the
                                         I*R drop makes cell voltages misleading under load */
/* Each channel is a half-bridge across two neighbouring cells with the
 * inductor on their midpoint. At 50 % duty nothing moves, and going above or
 * below 50 % pushes charge one way or the other. Which side is "forward"
 * depends on how Board 1 is wired, so confirm it with the EE team and flip
 * BALANCE_FORWARD_ABOVE_HALF if it turns out backwards. */
#define BALANCE_DUTY_OFFSET   0.10f   /* run at 60 % or 40 % duty */
#define BALANCE_FORWARD_ABOVE_HALF 1
#define BALANCE_PWM_HZ        100000  /* 100 kHz switching */

/* ---- Cell voltage sensing ----
 * Each cell goes through a differential amplifier with a gain of 0.75 before
 * the ADC (report Section 3.5.2), and the firmware divides by that gain to
 * get the cell voltage back. Once the board exists, calibrate each channel
 * against a multimeter at two points (around 3.0 V and 4.1 V) and put the
 * real numbers in CELL_GAIN and CELL_OFFSET_V in bms_hal_esp32.c. */
#define CELL_SENSE_GAIN       0.75f
#define ADC_FULL_SCALE_MV     3100    /* usable top of the ADC at 12 dB attenuation */
#define ADC_CLIP_RAW          4080    /* raw counts at or above this are treated as clipped */
#define ADC_OVERSAMPLE        4       /* reads averaged per channel per tick */

/* With a gain of 0.75 the ADC clips at 3.1 V / 0.75 = 4.13 V, which is below
 * the 4.25 V overvoltage limit. A clipped reading can't tell 4.14 V from
 * 4.5 V, so the HAL reports it as NAN and the safety code treats it as a
 * sensor fault. That's the safe choice, but it means a charge will be cut at
 * roughly 4.13 V. The gain of about 0.65 suggested in the report fixes it. */

/* Set to 1 to run the whole firmware on a bare ESP32-S3 dev board with fake
 * sensor values. Frames are tagged "src":"SIM" so the dashboard marks them as
 * synthetic. Set to 0 for the real control board. */
#ifndef BMS_SIMULATED_SENSORS
#define BMS_SIMULATED_SENSORS 1
#endif

/* ---- Sensors that aren't on the board yet ----
 * Rav's control board (Oct 30) has no NTCs and no INA240. Set these to 1 once
 * the parts and their ADC pins exist, and fill in the pins in bms_pins.h.
 * While they are 0, the firmware sends null for those readings and skips the
 * checks that need them. It never invents a number. In sim mode the fake
 * sensors count as fitted, so every check runs. */
#ifndef TEMP_SENSORS_FITTED
#define TEMP_SENSORS_FITTED BMS_SIMULATED_SENSORS
#endif
#ifndef CURRENT_SENSOR_FITTED
#define CURRENT_SENSOR_FITTED BMS_SIMULATED_SENSORS
#endif

/* NTC: 10 kOhm thermistor from the ADC pin to GND, fixed resistor from the
 * pin to 3.3 V. These are placeholders until the EE team picks the parts. */
#define NTC_R_FIXED_OHM       10000.0f
#define NTC_R25_OHM           10000.0f
#define NTC_BETA              3950.0f
#define NTC_SUPPLY_MV         3300.0f

/* INA240A2: gain of 50 V/V, REF pins at mid-supply so it reads both ways.
 * The shunt value is a placeholder. 4 mOhm keeps +/-6 A inside the ADC range
 * (1.65 V +/- 1.2 V). Flip I_SENSE_SIGN if discharge reads negative. */
#define I_SENSE_GAIN_V_PER_V  50.0f
#define I_SENSE_SHUNT_OHM     0.004f
#define I_SENSE_ZERO_MV       1650.0f
#define I_SENSE_SIGN          1.0f

/* ---- SoH diagnostic test (matches how the ML model was trained) ----
 * The model only knows the NASA test: rest, then about 2 A constant current
 * for at least 1000 s. Normal use doesn't look like that, so SoH only
 * updates after a dedicated test discharge on the DL24 (REQ-ML-02). */
#define SOH_LOAD_ON_A         1.5f    /* |I| above this counts as "load on", same as training */
#define SOH_TEST_I_MIN_A      1.8f    /* current must stay within 1.8 to 2.2 A */
#define SOH_TEST_I_MAX_A      2.2f
#define SOH_REST_I_MAX_A      0.10f   /* below this the pack counts as resting */
#define SOH_REST_MIN_S        600     /* 10 min of rest before a test counts */
#define SOH_RAMP_MAX_S        2       /* time allowed between "resting" and "load on" while the load ramps up */
#define SOH_SETTLE_S          5       /* current isn't range-checked for the first 5 s after load-on */
#define SOH_T_WINDOW_START_S  100     /* v_drop_window = V(100 s) - V(1000 s) */
#define SOH_T_WINDOW_END_S    1000

#endif /* BMS_CONFIG_H */
