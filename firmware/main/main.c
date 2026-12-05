/*
 * main.c
 *
 * Three FreeRTOS tasks (interface IF-6 in the report):
 *
 *   safety     1 kHz, highest priority, pinned to core 1
 *              read sensors -> fault state machine -> drive switches
 *   control    10 Hz, core 0
 *              SoH feature logger -> balancing decision -> drive balancers
 *              -> run the SoH model when a diagnostic test finishes
 *   telemetry  4 Hz, lowest priority, core 0
 *              one dashboard frame out over USB Serial/JTAG
 *
 * The tasks share one struct, guarded by a spinlock. Each task copies what
 * it needs and works on its own copy, so nobody holds the lock for long.
 * Data only flows out of the safety task. Nothing from the SoH model or the
 * control task ever feeds back into a safety decision.
 *
 * The safety task is on the task watchdog. If it ever hangs for a second
 * the chip resets, and the 10k pull-downs on the board hold every switch
 * off while it reboots into PRECHECK.
 *
 * Logs go to the same USB port as telemetry. The dashboard skips any line
 * that isn't a frame, but keep logging quiet anyway (sdkconfig.defaults sets
 * the level to WARN).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"

#include "bms_config.h"
#include "bms_hal.h"
#include "fault_state_machine.h"
#include "balancing.h"
#include "telemetry.h"
#include "soh_features.h"
#include "soh_model.h"

#if CONFIG_FREERTOS_HZ < 1000
#error "The safety task needs a 1 ms tick. Set CONFIG_FREERTOS_HZ=1000 (sdkconfig.defaults does this)."
#endif

static const char *TAG = "bms";

/* ---- Shared state ---- */
typedef struct {
    bms_t bms;
    bms_inputs_t in;
    balancer_t bal;
    float cell_soh[NUM_CELLS];
    bool soh_test_running;
} shared_t;

static shared_t s_shared;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* ---- Safety task: 1 kHz ---- */

/* One pass through the loop should take well under a tick. If it ever takes
 * longer than this, we log it once so it shows up during bring-up. The first
 * second is skipped because start-up (caches, first driver calls) is slow. */
#define SAFETY_BUDGET_US 800
#define SAFETY_WARMUP_TICKS 1000

static void safety_task(void *arg)
{
    (void)arg;
    bms_t bms;
    bms_inputs_t in;
    bms_init(&bms);
    bool warned_overrun = false;
    uint32_t loops = 0;

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(1000 / SAFETY_TICK_HZ);

    for (;;) {
        int64_t t0 = esp_timer_get_time();

        hal_read_inputs(&in);
        bms_safety_tick(&bms, &in);
        hal_apply_switches(&bms);
        hal_balancers_inhibit(!bms.balancing_allowed);   /* acts now, no waiting for the 10 Hz task */

        taskENTER_CRITICAL(&s_lock);
        s_shared.bms = bms;
        s_shared.in = in;
        taskEXIT_CRITICAL(&s_lock);

        esp_task_wdt_reset();

        int64_t used = esp_timer_get_time() - t0;
        if (loops < SAFETY_WARMUP_TICKS) {
            loops++;
        } else if (used > SAFETY_BUDGET_US && !warned_overrun) {
            ESP_LOGW(TAG, "safety loop took %lld us (budget %d us). "
                     "Lowering ADC_OVERSAMPLE in bms_config.h is the quickest fix.",
                     (long long)used, SAFETY_BUDGET_US);
            warned_overrun = true;
        }

        vTaskDelayUntil(&last, period);
    }
}

/* ---- Control task: 10 Hz ---- */
static void control_task(void *arg)
{
    (void)arg;
    balancer_t bal;
    soh_logger_t logger;
    balancer_init(&bal);
    soh_logger_init(&logger);

    bool model_ok = soh_model_init();
    if (!model_ok) {
        ESP_LOGE(TAG, "SoH model failed to load, SoH will stay null");
    }

    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(1000 / BALANCE_TICK_HZ);

    for (;;) {
        bms_t bms;
        bms_inputs_t in;
        taskENTER_CRITICAL(&s_lock);
        bms = s_shared.bms;
        in = s_shared.in;
        taskEXIT_CRITICAL(&s_lock);

        /* SoH logger first, because a running test blocks balancing */
        soh_logger_update(&logger, in.cell_v, in.cell_t, in.pack_i, bms.bypassed_cell);
        bool testing = soh_logger_busy(&logger);

        balancer_update(&bal, in.cell_v, bms.balancing_allowed && !testing,
                        bms.bypassed_cell, in.pack_i);
        hal_apply_balancers(&bal);   /* the HAL refuses to enable anything while safety inhibits it */

        float dw[NUM_CELLS], tr[NUM_CELLS];
        bool new_soh = soh_features_take(&logger, dw, tr);
        float soh[NUM_CELLS] = { NAN, NAN, NAN, NAN };
        if (new_soh) {
            for (int c = 0; c < NUM_CELLS; c++) {
                soh[c] = model_ok ? soh_model_predict(dw[c], tr[c]) : NAN;
            }
        }

        taskENTER_CRITICAL(&s_lock);
        s_shared.bal = bal;
        s_shared.soh_test_running = testing;
        if (new_soh) {
            memcpy(s_shared.cell_soh, soh, sizeof soh);
        }
        taskEXIT_CRITICAL(&s_lock);

        vTaskDelayUntil(&last, period);
    }
}

/* ---- Telemetry task: 4 Hz ---- */
static void telemetry_task(void *arg)
{
    (void)arg;
    static char frame[TELEMETRY_MAX_FRAME];
    uint32_t seq = 0;

    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(TELEMETRY_PERIOD_MS);

    for (;;) {
        shared_t snap;
        taskENTER_CRITICAL(&s_lock);
        snap = s_shared;
        taskEXIT_CRITICAL(&s_lock);

        telemetry_snapshot_t t = {
            .seq = ++seq,
            .mcu_ms = (uint32_t)(esp_timer_get_time() / 1000),
            .src = BMS_SIMULATED_SENSORS ? "SIM" : NULL,
            .bms = &snap.bms,
            .in = &snap.in,
            .bal = &snap.bal,
        };
        memcpy(t.cell_soh, snap.cell_soh, sizeof t.cell_soh);

        size_t n = telemetry_build_frame(frame, sizeof frame, &t);
        if (n > 0) {
            fwrite(frame, 1, n, stdout);
            fflush(stdout);
        }

        vTaskDelayUntil(&last, period);
    }
}

void app_main(void)
{
    hal_init();   /* every switch and balancer is off after this */

    bms_init(&s_shared.bms);
    balancer_init(&s_shared.bal);
    for (int c = 0; c < NUM_CELLS; c++) {
        s_shared.cell_soh[c] = NAN;
        s_shared.in.cell_v[c] = NAN;
        s_shared.in.cell_t[c] = NAN;
    }
    s_shared.in.pack_i = NAN;

    xTaskCreatePinnedToCore(safety_task, "safety", 4096, NULL, configMAX_PRIORITIES - 2, NULL, 1);
    xTaskCreatePinnedToCore(control_task, "control", 8192, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(telemetry_task, "telemetry", 6144, NULL, 3, NULL, 0);
}
