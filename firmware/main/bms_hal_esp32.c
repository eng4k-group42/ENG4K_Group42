/*
 * bms_hal_esp32.c
 *
 * ESP32-S3 hardware layer, written for ESP-IDF v5.3.
 *   - ADC1 one-shot reads with the S3's curve-fitting calibration, averaged
 *   - plain GPIO for the 8 inline/bypass switch lines (VOM1271T LEDs)
 *   - LEDC at 100 kHz for the 3 balancer PWM lines, plain GPIO for their
 *     enables. The LM5106 makes its own dead time, so one PWM per channel
 *     is enough.
 *
 * With BMS_SIMULATED_SENSORS = 1 nothing is read from the ADC and the cells
 * are faked, so it runs on a bare ESP32-S3 dev board. Holding the BOOT
 * button (IO0) in sim mode heats "cell 3" to 60 C, which is an easy way to
 * show the bypass sequence on the dashboard.
 */
#include <math.h>
#include <stdlib.h>
#include "bms_hal.h"
#include "bms_config.h"
#include "bms_pins.h"

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "bms_hal";

static const gpio_num_t INLINE_PINS[NUM_CELLS] = { PIN_INLINE_SW1, PIN_INLINE_SW2, PIN_INLINE_SW3, PIN_INLINE_SW4 };
static const gpio_num_t BYPASS_PINS[NUM_CELLS] = { PIN_BYPASS_SW1, PIN_BYPASS_SW2, PIN_BYPASS_SW3, PIN_BYPASS_SW4 };
static const gpio_num_t PWM_PINS[NUM_BALANCERS] = { PIN_PWM_BAL1, PIN_PWM_BAL2, PIN_PWM_BAL3 };
static const gpio_num_t EN_PINS[NUM_BALANCERS]  = { PIN_EN_BAL1, PIN_EN_BAL2, PIN_EN_BAL3 };

#define LEDC_MODE      LEDC_LOW_SPEED_MODE       /* the S3 only has low-speed mode */
#define LEDC_TIMER     LEDC_TIMER_0
#define LEDC_RES       LEDC_TIMER_8_BIT          /* 256 steps; the most 80 MHz allows at 100 kHz is 9 bits */
#define LEDC_MAX_DUTY  ((1u << 8) - 1u)

/* The safety task (core 1) and the control task (core 0) both touch the
 * balancer enables. This lock and flag make sure the control task can't
 * switch a channel back on in the gap after the safety task killed it. */
static portMUX_TYPE s_bal_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_bal_inhibit = true;   /* nothing switches until the safety task allows it */

/* ======================================================================
 * Analog inputs (real board only)
 * ==================================================================== */
#if !BMS_SIMULATED_SENSORS

#if TEMP_SENSORS_FITTED && !(defined(ADC_CH_NTC_1) && defined(ADC_CH_NTC_2) && \
                             defined(ADC_CH_NTC_3) && defined(ADC_CH_NTC_4))
#error "TEMP_SENSORS_FITTED is 1 but the NTC ADC channels aren't set in bms_pins.h"
#endif
#if CURRENT_SENSOR_FITTED && !defined(ADC_CH_I_SENSE)
#error "CURRENT_SENSOR_FITTED is 1 but ADC_CH_I_SENSE isn't set in bms_pins.h"
#endif

/*
 * Cell volts = ADC volts / gain + offset, per channel. Both start at the
 * design values. After the two-point multimeter calibration, put each
 * channel's real gain and offset here.
 */
static const float CELL_GAIN[NUM_CELLS]     = { CELL_SENSE_GAIN, CELL_SENSE_GAIN, CELL_SENSE_GAIN, CELL_SENSE_GAIN };
static const float CELL_OFFSET_V[NUM_CELLS] = { 0.0f, 0.0f, 0.0f, 0.0f };

static const adc_channel_t CELL_CH[NUM_CELLS] = { ADC_CH_CELL_1, ADC_CH_CELL_2, ADC_CH_CELL_3, ADC_CH_CELL_4 };
#if TEMP_SENSORS_FITTED
static const adc_channel_t NTC_CH[NUM_CELLS] = { ADC_CH_NTC_1, ADC_CH_NTC_2, ADC_CH_NTC_3, ADC_CH_NTC_4 };
#endif

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static bool s_cali_ok;

static void adc_add_channel(adc_channel_t ch)
{
    adc_oneshot_chan_cfg_t cfg = {
        .atten = ADC_ATTEN_DB_12,       /* about 0 to 3.1 V */
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, ch, &cfg));
}

static void adc_init(void)
{
    adc_oneshot_unit_init_cfg_t unit = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &s_adc));

    for (int i = 0; i < NUM_CELLS; i++) {
        adc_add_channel(CELL_CH[i]);
    }
#if TEMP_SENSORS_FITTED
    for (int i = 0; i < NUM_CELLS; i++) {
        adc_add_channel(NTC_CH[i]);
    }
#endif
#if CURRENT_SENSOR_FITTED
    adc_add_channel(ADC_CH_I_SENSE);
#endif

    adc_cali_curve_fitting_config_t cc = {
        .unit_id = ADC_UNIT_1,
        .chan = CELL_CH[0],   /* the S3 scheme is per unit + attenuation, the channel is ignored */
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    s_cali_ok = adc_cali_create_scheme_curve_fitting(&cc, &s_cali) == ESP_OK;
    if (!s_cali_ok) {
        ESP_LOGW(TAG, "no ADC calibration in eFuse, readings will be rough");
    }

    float top_v = (ADC_FULL_SCALE_MV / 1000.0f) / CELL_SENSE_GAIN;
    if (top_v < V_MAX_CELL_V) {
        ESP_LOGW(TAG, "cell sense tops out at %.2f V, below the %.2f V OV limit. "
                 "Readings at the top will count as sensor faults. Lower the gain.",
                 (double)top_v, (double)V_MAX_CELL_V);
    }
}

/* Averages ADC_OVERSAMPLE reads and returns millivolts at the pin.
 * Returns NAN if a read fails or the input is clipped at the top. */
static float read_mv(adc_channel_t ch)
{
    int sum = 0;
    for (int n = 0; n < ADC_OVERSAMPLE; n++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, ch, &raw) != ESP_OK) {
            return NAN;
        }
        sum += raw;
    }
    int raw = sum / ADC_OVERSAMPLE;
    if (raw >= ADC_CLIP_RAW) {
        return NAN;   /* clipped: the real value could be anything above the top */
    }
    int mv = 0;
    if (!s_cali_ok || adc_cali_raw_to_voltage(s_cali, raw, &mv) != ESP_OK) {
        mv = raw * ADC_FULL_SCALE_MV / 4095;
    }
    return (float)mv;
}

static float read_cell_v(int i)
{
    float mv = read_mv(CELL_CH[i]);
    return (mv / 1000.0f) / CELL_GAIN[i] + CELL_OFFSET_V[i];   /* NaN stays NaN */
}

#if TEMP_SENSORS_FITTED
/* Beta equation for the NTC. An open or shorted thermistor gives NaN or a
 * silly temperature, and the safety code's plausibility check catches it. */
static float read_cell_t(int i)
{
    float mv = read_mv(NTC_CH[i]);
    if (isnan(mv) || mv <= 0.0f || mv >= NTC_SUPPLY_MV) {
        return NAN;
    }
    float r_ntc = NTC_R_FIXED_OHM * mv / (NTC_SUPPLY_MV - mv);
    float inv_t = 1.0f / 298.15f + logf(r_ntc / NTC_R25_OHM) / NTC_BETA;
    return 1.0f / inv_t - 273.15f;
}
#endif

#if CURRENT_SENSOR_FITTED
static float read_pack_i(void)
{
    float mv = read_mv(ADC_CH_I_SENSE);
    float shunt_v = ((mv - I_SENSE_ZERO_MV) / 1000.0f) / I_SENSE_GAIN_V_PER_V;
    return I_SENSE_SIGN * shunt_v / I_SENSE_SHUNT_OHM;
}
#endif

#endif /* !BMS_SIMULATED_SENSORS */

/* ======================================================================
 * Outputs
 * ==================================================================== */
static void outputs_init(void)
{
    uint64_t mask = 0;
    for (int i = 0; i < NUM_CELLS; i++) {
        mask |= 1ULL << INLINE_PINS[i];
        mask |= 1ULL << BYPASS_PINS[i];
    }
    for (int k = 0; k < NUM_BALANCERS; k++) {
        mask |= 1ULL << EN_PINS[k];
    }
    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,   /* the board already has 10k pull-downs */
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    /* The pull-downs hold every line low until here, and gpio_config leaves
     * the output latch at 0, but set them explicitly anyway. */
    for (int i = 0; i < NUM_CELLS; i++) {
        gpio_set_level(INLINE_PINS[i], 0);
        gpio_set_level(BYPASS_PINS[i], 0);
    }
    for (int k = 0; k < NUM_BALANCERS; k++) {
        gpio_set_level(EN_PINS[k], 0);
    }
}

static void pwm_init(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_MODE,
        .duty_resolution = LEDC_RES,
        .timer_num = LEDC_TIMER,
        .freq_hz = BALANCE_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    for (int k = 0; k < NUM_BALANCERS; k++) {
        ledc_channel_config_t ch = {
            .gpio_num = PWM_PINS[k],
            .speed_mode = LEDC_MODE,
            .channel = (ledc_channel_t)k,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = LEDC_TIMER,
            .duty = 0,
            .hpoint = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&ch));
    }
}

void hal_init(void)
{
    outputs_init();
    pwm_init();
#if BMS_SIMULATED_SENSORS
    gpio_config_t boot_btn = {
        .pin_bit_mask = 1ULL << GPIO_NUM_0,     /* BOOT button for fault injection */
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&boot_btn));
    ESP_LOGW(TAG, "SIMULATED SENSORS: not reading real cells");
#else
    adc_init();
#endif
}

/* ======================================================================
 * Inputs
 * ==================================================================== */
#if BMS_SIMULATED_SENSORS
static float noise(float amp)
{
    return amp * ((float)(rand() % 2001) / 1000.0f - 1.0f);
}
#endif

void hal_read_inputs(bms_inputs_t *in)
{
#if BMS_SIMULATED_SENSORS
    /* A slowly discharging pack where cell 1 sits a bit high, so balancing
     * kicks in, and cell 3 is the weak one. */
    float t_s = (float)(esp_timer_get_time() / 1000000.0);
    float base = 3.90f - 0.00002f * t_s;
    in->cell_v[0] = base + 0.045f + noise(0.002f);
    in->cell_v[1] = base + noise(0.002f);
    in->cell_v[2] = base - 0.010f + noise(0.002f);
    in->cell_v[3] = base + 0.005f + noise(0.002f);
    for (int i = 0; i < NUM_CELLS; i++) {
        in->cell_t[i] = 25.0f + (i == 2 ? 3.0f : 0.0f) + noise(0.2f);
    }
    if (gpio_get_level(GPIO_NUM_0) == 0) {
        in->cell_t[2] = 60.0f;   /* BOOT held: fake an overheating cell 3 */
    }
    in->pack_i = 0.5f + noise(0.02f);
#else
    for (int i = 0; i < NUM_CELLS; i++) {
        in->cell_v[i] = read_cell_v(i);
#if TEMP_SENSORS_FITTED
        in->cell_t[i] = read_cell_t(i);
#else
        in->cell_t[i] = NAN;
#endif
    }
#if CURRENT_SENSOR_FITTED
    in->pack_i = read_pack_i();
#else
    in->pack_i = NAN;
#endif
#endif
}

void hal_apply_switches(const bms_t *bms)
{
    /* Pass 1: everything that should be OFF goes off */
    for (int i = 0; i < NUM_CELLS; i++) {
        if (!bms->inline_on[i]) gpio_set_level(INLINE_PINS[i], 0);
        if (!bms->bypass_on[i]) gpio_set_level(BYPASS_PINS[i], 0);
    }
    /* Pass 2: then what should be ON comes on, never both for one cell */
    for (int i = 0; i < NUM_CELLS; i++) {
        if (bms->inline_on[i] && bms->bypass_on[i]) {
            continue;   /* the state machine never asks for this; refuse anyway */
        }
        if (bms->inline_on[i]) gpio_set_level(INLINE_PINS[i], 1);
        if (bms->bypass_on[i]) gpio_set_level(BYPASS_PINS[i], 1);
    }
}

/* ======================================================================
 * Balancers
 * ==================================================================== */
static void set_duty(int k, float duty)
{
    uint32_t d = (uint32_t)lroundf(duty * (float)LEDC_MAX_DUTY);
    ledc_set_duty(LEDC_MODE, (ledc_channel_t)k, d);
    ledc_update_duty(LEDC_MODE, (ledc_channel_t)k);
}

void hal_balancers_inhibit(bool inhibit)
{
    bool was;
    taskENTER_CRITICAL(&s_bal_lock);
    was = s_bal_inhibit;
    s_bal_inhibit = inhibit;
    if (inhibit) {
        for (int k = 0; k < NUM_BALANCERS; k++) {
            gpio_set_level(EN_PINS[k], 0);   /* drivers off first, inside the lock */
        }
    }
    taskEXIT_CRITICAL(&s_bal_lock);

    if (inhibit && !was) {
        for (int k = 0; k < NUM_BALANCERS; k++) {
            set_duty(k, 0.0f);   /* then park the PWM, once, outside the lock */
        }
    }
}

void hal_apply_balancers(const balancer_t *bal)
{
    for (int k = 0; k < NUM_BALANCERS; k++) {
        if (bal->dir[k] == BAL_IDLE) {
            taskENTER_CRITICAL(&s_bal_lock);
            gpio_set_level(EN_PINS[k], 0);
            taskEXIT_CRITICAL(&s_bal_lock);
            set_duty(k, 0.0f);
            continue;
        }

        bool above = (bal->dir[k] == BAL_FORWARD) == (BALANCE_FORWARD_ABOVE_HALF != 0);
        set_duty(k, 0.5f + (above ? BALANCE_DUTY_OFFSET : -BALANCE_DUTY_OFFSET));

        /* PWM is set up first, then the enable, and only if safety still allows it */
        taskENTER_CRITICAL(&s_bal_lock);
        gpio_set_level(EN_PINS[k], s_bal_inhibit ? 0 : 1);
        taskEXIT_CRITICAL(&s_bal_lock);
    }
}
