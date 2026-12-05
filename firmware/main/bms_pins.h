/*
 * bms_pins.h
 *
 * ESP32-S3-WROOM-1 pin map, read straight from Rav's Control_Board.kicad_sch
 * (the Oct 30 version). If the schematic changes, change this file to match.
 *
 * Every switch line has a 10k pull-down on the board, so every switch is OFF
 * while the ESP32 is in reset. GPIO high = switch on.
 */
#ifndef BMS_PINS_H
#define BMS_PINS_H

/* Cell voltage sense (differential amp front end into ADC1). ADC2 is shared
 * with the Wi-Fi radio, so everything analog stays on ADC1. */
#define PIN_CELL_SENSE_1   1    /* IO1 = ADC1_CH0 */
#define PIN_CELL_SENSE_2   2    /* IO2 = ADC1_CH1 */
#define PIN_CELL_SENSE_3   3    /* IO3 = ADC1_CH2 */
#define PIN_CELL_SENSE_4   9    /* IO9 = ADC1_CH8 (moved off IO21, which has no ADC) */

#define ADC_CH_CELL_1      ADC_CHANNEL_0
#define ADC_CH_CELL_2      ADC_CHANNEL_1
#define ADC_CH_CELL_3      ADC_CHANNEL_2
#define ADC_CH_CELL_4      ADC_CHANNEL_8

/* Inline (series) switches, through the VOM1271T drivers */
#define PIN_INLINE_SW1     10
#define PIN_INLINE_SW2     11
#define PIN_INLINE_SW3     12
#define PIN_INLINE_SW4     13

/* Bypass switches */
#define PIN_BYPASS_SW1     14
#define PIN_BYPASS_SW2     15
#define PIN_BYPASS_SW3     16
#define PIN_BYPASS_SW4     17

/* Balancer channels: one PWM and one enable per channel */
#define PIN_PWM_BAL1       4
#define PIN_PWM_BAL2       5
#define PIN_PWM_BAL3       6
#define PIN_EN_BAL1        7
#define PIN_EN_BAL2        8
#define PIN_EN_BAL3        21

/*
 * Not on the board yet: 4 NTCs and the INA240 current sense output. That's 5
 * more analog inputs, but IO1 to IO10 (all of ADC1) are already taken by the
 * lines above. The EE team has to move some PWM, EN or switch lines off IO4
 * to IO8 and IO10 to free ADC1 pins. Once that's decided, uncomment these,
 * fill in the channels and set TEMP_SENSORS_FITTED / CURRENT_SENSOR_FITTED
 * to 1 in bms_config.h. The build stops with an error if a sensor is marked
 * fitted but its channel is missing here.
 */
/* #define ADC_CH_NTC_1   ADC_CHANNEL_?   */
/* #define ADC_CH_NTC_2   ADC_CHANNEL_?   */
/* #define ADC_CH_NTC_3   ADC_CHANNEL_?   */
/* #define ADC_CH_NTC_4   ADC_CHANNEL_?   */
/* #define ADC_CH_I_SENSE ADC_CHANNEL_?   */

/* USB: IO19 (D-) and IO20 (D+) go to the S3's built-in USB Serial/JTAG.
 * Telemetry goes out on that port, so no USB-UART adapter is needed. */

#endif /* BMS_PINS_H */
