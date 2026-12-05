/*
 * test_main.c
 *
 * Laptop tests for the plain-C parts of the firmware. No ESP32 needed.
 *
 *   cd firmware/test
 *   make            # builds and runs everything
 *
 * The tests force TEMP_SENSORS_FITTED and CURRENT_SENSOR_FITTED on (see the
 * Makefile), so every check in the state machine gets exercised.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fault_state_machine.h"
#include "balancing.h"
#include "telemetry.h"
#include "soh_features.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { failures++; printf("  FAIL: %s (line %d)\n", msg, __LINE__); } \
} while (0)

static void healthy(bms_inputs_t *in)
{
    for (int i = 0; i < NUM_CELLS; i++) {
        in->cell_v[i] = 3.70f;
        in->cell_t[i] = 25.0f;
    }
    in->pack_i = 1.0f;
}

/* Boots the state machine through PRECHECK into NORMAL. */
static void boot(bms_t *bms, bms_inputs_t *in)
{
    bms_init(bms);
    healthy(in);
    for (int k = 0; k < 20; k++) {
        bms_safety_tick(bms, in);
    }
}

/* Runs n ticks and fails if inline and bypass are ever on together. */
static void run_ticks(bms_t *bms, const bms_inputs_t *in, int n)
{
    for (int k = 0; k < n; k++) {
        bms_safety_tick(bms, in);
        for (int i = 0; i < NUM_CELLS; i++) {
            CHECK(!(bms->inline_on[i] && bms->bypass_on[i]), "inline and bypass on together");
        }
    }
}

static void test_precheck(void)
{
    printf("precheck\n");
    bms_t bms;
    bms_inputs_t in;
    bms_init(&bms);
    healthy(&in);
    CHECK(bms.state == BMS_STATE_PRECHECK, "starts in PRECHECK");
    for (int i = 0; i < NUM_CELLS; i++) {
        CHECK(!bms.inline_on[i] && !bms.bypass_on[i], "all switches off at power-up");
    }
    in.cell_v[1] = NAN;
    run_ticks(&bms, &in, 50);
    CHECK(bms.state == BMS_STATE_PRECHECK, "a bad reading keeps it in PRECHECK");
    healthy(&in);
    run_ticks(&bms, &in, 20);
    CHECK(bms.state == BMS_STATE_NORMAL, "good readings move it to NORMAL");
    CHECK(bms.inline_on[0] && bms.inline_on[3], "string closed in NORMAL");

    /* A pack that powers up with one hot cell comes up in 3S */
    bms_init(&bms);
    healthy(&in);
    in.cell_t[2] = 60.0f;
    run_ticks(&bms, &in, 30);
    CHECK(bms.state == BMS_STATE_DEGRADED_3S && bms.bypass_on[2], "hot cell at power-up gets bypassed");
}

static void test_overtemp_break_before_make(void)
{
    printf("over-temperature on cell 3, break before make\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);

    in.cell_t[2] = 60.0f;
    int opened_at = -1, bypassed_at = -1;
    for (int k = 1; k <= 20; k++) {
        bms_safety_tick(&bms, &in);
        CHECK(!(bms.inline_on[2] && bms.bypass_on[2]), "no shoot-through on cell 3");
        if (opened_at < 0 && !bms.inline_on[2]) opened_at = k;
        if (bypassed_at < 0 && bms.bypass_on[2]) bypassed_at = k;
    }
    printf("  inline opened on tick %d, bypass closed on tick %d\n", opened_at, bypassed_at);
    CHECK(opened_at == FAULT_DEBOUNCE_TICKS, "inline opens after the debounce");
    CHECK(bypassed_at > opened_at, "bypass closes after inline opens");
    CHECK(bypassed_at - opened_at >= BYPASS_DEADTIME_TICKS, "dead time respected");
    CHECK(bms.state == BMS_STATE_DEGRADED_3S, "ends in DEGRADED_3S");
    CHECK(bms.cell_fault[2] == FAULT_OVERTEMPERATURE, "fault recorded on cell 3");
    CHECK(bms.inline_on[0] && bms.inline_on[1] && bms.inline_on[3], "other cells still in the string");
}

static void test_spike_is_ignored(void)
{
    printf("one noisy sample doesn't trip\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.cell_v[0] = 4.40f;
    bms_safety_tick(&bms, &in);
    healthy(&in);
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_NORMAL, "still NORMAL after a 1-tick spike");
}

static void test_degraded_still_protects(void)
{
    printf("faults are still caught in 3S mode\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.cell_t[2] = 60.0f;
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_DEGRADED_3S, "in 3S");

    in.cell_t[0] = 90.0f;
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_SHUTDOWN, "second hot cell -> SHUTDOWN");
    CHECK(bms.pack_fault == FAULT_SECOND_CELL, "reason is SECOND_CELL");
    for (int i = 0; i < NUM_CELLS; i++) {
        CHECK(!bms.inline_on[i] && !bms.bypass_on[i], "everything open in SHUTDOWN");
    }

    boot(&bms, &in);
    in.cell_t[2] = 60.0f;
    run_ticks(&bms, &in, 10);
    in.cell_t[2] = 25.0f;
    in.pack_i = 20.0f;
    run_ticks(&bms, &in, 5);
    CHECK(bms.state == BMS_STATE_SHUTDOWN, "overcurrent in 3S -> SHUTDOWN");
}

static void test_overcurrent_both_ways(void)
{
    printf("overcurrent in both directions\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.pack_i = 20.0f;
    run_ticks(&bms, &in, 5);
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_OVERCURRENT, "+20 A trips");

    boot(&bms, &in);
    in.pack_i = -20.0f;
    run_ticks(&bms, &in, 5);
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_OVERCURRENT, "-20 A trips too");

    boot(&bms, &in);
    in.pack_i = 5.9f;
    run_ticks(&bms, &in, 100);
    CHECK(bms.state == BMS_STATE_NORMAL, "5.9 A is fine");
}

static void test_broken_sensor(void)
{
    printf("broken sensors shut the pack down (REQ-SAFE-05)\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.cell_t[1] = NAN;
    run_ticks(&bms, &in, 10);
    CHECK(bms.cell_fault[1] == FAULT_SENSOR, "NaN temperature -> SENSOR fault on that cell");
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_SENSOR, "and the pack shuts down");
    for (int i = 0; i < NUM_CELLS; i++) {
        CHECK(!bms.inline_on[i] && !bms.bypass_on[i], "everything open after a sensor fault");
    }

    boot(&bms, &in);
    in.cell_v[3] = 0.0f;   /* open sense wire */
    run_ticks(&bms, &in, 10);
    CHECK(bms.cell_fault[3] == FAULT_SENSOR && bms.state == BMS_STATE_SHUTDOWN, "0 V reading -> SENSOR, SHUTDOWN");

    boot(&bms, &in);
    in.cell_v[0] = NAN;    /* one failed or clipped ADC read */
    bms_safety_tick(&bms, &in);
    healthy(&in);
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_NORMAL, "a single bad read is debounced away");

    boot(&bms, &in);
    in.pack_i = NAN;
    run_ticks(&bms, &in, FAULT_DEBOUNCE_TICKS - 1);
    CHECK(bms.state == BMS_STATE_NORMAL, "lost current sensor is debounced too");
    run_ticks(&bms, &in, 1);
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_SENSOR, "lost current sensor -> SHUTDOWN");

    boot(&bms, &in);
    in.cell_v[2] = 2.30f;  /* a real undervoltage, the fault-toggle demo */
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_DEGRADED_3S && bms.cell_fault[2] == FAULT_UNDERVOLTAGE, "2.3 V is a cell fault, so it bypasses");
}

static void test_two_cells_same_tick(void)
{
    printf("two cells going bad at once\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.cell_v[0] = 2.0f;
    in.cell_v[3] = 2.0f;
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_SECOND_CELL, "two at once -> SHUTDOWN, not a bypass");
}

static void test_shutdown_latches(void)
{
    printf("shutdown latches\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.pack_i = 20.0f;
    run_ticks(&bms, &in, 5);
    healthy(&in);
    run_ticks(&bms, &in, 1000);
    CHECK(bms.state == BMS_STATE_SHUTDOWN, "still SHUTDOWN after the fault clears");
    for (int i = 0; i < NUM_CELLS; i++) {
        CHECK(!bms.inline_on[i] && !bms.bypass_on[i], "and still all open");
    }
    CHECK(!bms.balancing_allowed, "balancing stays off");
}

static void test_precheck_current(void)
{
    printf("precheck waits for the current sensor\n");
    bms_t bms;
    bms_inputs_t in;
    bms_init(&bms);
    healthy(&in);
    in.pack_i = NAN;
    run_ticks(&bms, &in, 50);
    CHECK(bms.state == BMS_STATE_PRECHECK, "no current reading -> stay in PRECHECK");
    in.pack_i = 0.0f;
    run_ticks(&bms, &in, PRECHECK_GOOD_TICKS - 1);
    CHECK(bms.state == BMS_STATE_PRECHECK, "needs PRECHECK_GOOD_TICKS clean ticks");
    run_ticks(&bms, &in, 1);
    CHECK(bms.state == BMS_STATE_NORMAL, "then closes the string");
}

static void test_cold_charge(void)
{
    printf("no charging below 0 C\n");
    bms_t bms;
    bms_inputs_t in;
    boot(&bms, &in);
    in.cell_t[0] = -5.0f;
    in.pack_i = 0.5f;   /* discharging cold is allowed */
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_NORMAL, "discharging at -5 C is OK");
    in.pack_i = -1.0f;  /* charging */
    run_ticks(&bms, &in, 10);
    CHECK(bms.state == BMS_STATE_SHUTDOWN && bms.pack_fault == FAULT_UNDERTEMP_CHARGE, "charging at -5 C trips");
}

static void test_balancing(void)
{
    printf("balancing\n");
    balancer_t b;
    balancer_init(&b);
    float v[NUM_CELLS] = { 3.75f, 3.70f, 3.70f, 3.70f };

    balancer_update(&b, v, true, -1, 0.2f);
    CHECK(b.dir[0] == BAL_FORWARD, "50 mV gap starts channel 1 forward");
    CHECK(b.dir[1] == BAL_IDLE && b.dir[2] == BAL_IDLE, "others stay idle");

    v[0] = 3.72f;  /* gap 20 mV, between stop and start */
    balancer_update(&b, v, true, -1, 0.2f);
    CHECK(b.dir[0] == BAL_FORWARD, "keeps going inside the hysteresis band");

    v[0] = 3.67f;  /* overshoot: now 30 mV the other way */
    balancer_update(&b, v, true, -1, 0.2f);
    CHECK(b.dir[0] == BAL_IDLE, "stops on overshoot instead of pushing the wrong way");

    v[0] = 3.75f;
    balancer_update(&b, v, true, -1, 0.2f);
    CHECK(b.dir[0] == BAL_FORWARD, "restarts");
    balancer_update(&b, v, false, -1, 0.2f);
    CHECK(b.dir[0] == BAL_IDLE, "safety says no -> idle");

    float v2[NUM_CELLS] = { 3.70f, 3.80f, 3.70f, 3.60f };
    balancer_init(&b);
    balancer_update(&b, v2, true, 1, 0.2f);   /* cell 2 bypassed */
    CHECK(b.dir[0] == BAL_IDLE && b.dir[1] == BAL_IDLE, "channels touching the bypassed cell stay off");
    CHECK(b.dir[2] == BAL_FORWARD, "channel 3 still works");

    balancer_init(&b);
    balancer_update(&b, v, true, -1, 3.0f);
    CHECK(b.dir[0] == BAL_IDLE, "no balancing under heavy load");
}

static void test_crc(void)
{
    printf("CRC-32\n");
    CHECK(crc32_ieee("123456789", 9) == 0xCBF43926u, "check value CBF43926");
}

/* Prints frames to frames.txt so check_frames.py can run them through the
 * dashboard's own parser. */
static void write_frames(void)
{
    printf("writing sample frames\n");
    FILE *f = fopen("frames.txt", "w");
    if (!f) {
        CHECK(0, "open frames.txt");
        return;
    }
    char buf[TELEMETRY_MAX_FRAME];
    bms_t bms;
    bms_inputs_t in;
    balancer_t bal;
    balancer_init(&bal);
    telemetry_snapshot_t s = { 0, 0, "SIM", &bms, &in, &bal, { NAN, NAN, NAN, NAN } };

    boot(&bms, &in);
    in.cell_v[0] = 3.75f;
    balancer_update(&bal, in.cell_v, bms.balancing_allowed, bms.bypassed_cell, 0.2f);
    for (int k = 0; k < 3; k++) {
        s.seq++; s.mcu_ms += 250;
        size_t n = telemetry_build_frame(buf, sizeof buf, &s);
        CHECK(n > 0, "frame fits");
        fputs(buf, f);
    }

    s.cell_soh[0] = 91.3f;
    s.cell_soh[1] = 88.0f;
    in.cell_t[2] = 60.0f;
    run_ticks(&bms, &in, 10);
    balancer_update(&bal, in.cell_v, bms.balancing_allowed, bms.bypassed_cell, 0.2f);
    s.seq++; s.mcu_ms += 250;
    telemetry_build_frame(buf, sizeof buf, &s);
    fputs(buf, f);
    CHECK(strstr(buf, "\"state\":\"ISOLATED\"") != NULL, "3S shows as ISOLATED");

    in.pack_i = 20.0f;
    run_ticks(&bms, &in, 5);
    s.seq++; s.mcu_ms += 250;
    telemetry_build_frame(buf, sizeof buf, &s);
    fputs(buf, f);
    CHECK(strstr(buf, "SHUTDOWN") != NULL, "shutdown is reported");

    bms_init(&bms);
    healthy(&in);
    in.cell_t[0] = in.cell_t[1] = in.cell_t[2] = in.cell_t[3] = NAN;
    in.pack_i = NAN;
    s.seq++; s.mcu_ms += 250;
    telemetry_build_frame(buf, sizeof buf, &s);
    fputs(buf, f);
    CHECK(strstr(buf, "\"t\":null") != NULL, "missing sensors go out as null");

    fclose(f);
}

static void test_soh_logger(void)
{
    printf("SoH feature logger\n");
    soh_logger_t lg;
    soh_logger_init(&lg);
    float v[NUM_CELLS], t[NUM_CELLS], dw[NUM_CELLS], tr[NUM_CELLS];
    const float dt = 1.0f / BALANCE_TICK_HZ;   /* only used to build the fake discharge curve */

    /* 10 min rest at 24 C */
    for (int c = 0; c < NUM_CELLS; c++) { v[c] = 4.10f; t[c] = 24.0f; }
    for (int k = 0; k < SOH_REST_MIN_S * BALANCE_TICK_HZ + 5; k++) {
        soh_logger_update(&lg, v, t, 0.0f, -1);
    }
    CHECK(lg.state == SOH_TEST_ARMED, "armed after rest");

    /* 2 A discharge: voltage falls 0.3 mV/s, temperature rises 6.5 C over 1000 s */
    float time = 0.0f;
    for (int k = 0; k < 1100 * BALANCE_TICK_HZ; k++) {
        for (int c = 0; c < NUM_CELLS; c++) {
            v[c] = 3.95f - 0.0003f * time - 0.01f * c;
            t[c] = 24.0f + 0.0065f * time;
        }
        soh_logger_update(&lg, v, t, 2.0f, -1);
        time += dt;
        if (lg.state == SOH_TEST_DONE) break;
    }
    CHECK(soh_features_take(&lg, dw, tr), "features ready after 1000 s");
    printf("  cell 1: v_drop_window %.4f V (expect ~0.27), temp_rise %.2f C (expect ~6.5)\n", dw[0], tr[0]);
    CHECK(fabsf(dw[0] - 0.27f) < 0.002f, "v_drop_window right");
    CHECK(fabsf(tr[0] - 6.5f) < 0.05f, "temp_rise right");

    /* A discharge at 3 A must not count */
    soh_logger_init(&lg);
    for (int k = 0; k < SOH_REST_MIN_S * BALANCE_TICK_HZ + 5; k++) soh_logger_update(&lg, v, t, 0.0f, -1);
    for (int k = 0; k < 200; k++) soh_logger_update(&lg, v, t, 3.0f, -1);
    CHECK(lg.state == SOH_TEST_WAITING_FOR_REST, "3 A discharge is rejected");

    /* The load ramps through 1 A for half a second before reaching 2 A */
    soh_logger_init(&lg);
    for (int k = 0; k < SOH_REST_MIN_S * BALANCE_TICK_HZ + 5; k++) soh_logger_update(&lg, v, t, 0.0f, -1);
    for (int k = 0; k < 5; k++) soh_logger_update(&lg, v, t, 1.0f, -1);
    CHECK(lg.state == SOH_TEST_ARMED, "a short ramp keeps it armed");
    soh_logger_update(&lg, v, t, 2.0f, -1);
    CHECK(lg.state == SOH_TEST_RUNNING, "and 2 A starts the test");

    /* Sitting at 1 A is not a ramp */
    soh_logger_init(&lg);
    for (int k = 0; k < SOH_REST_MIN_S * BALANCE_TICK_HZ + 5; k++) soh_logger_update(&lg, v, t, 0.0f, -1);
    for (int k = 0; k < 50; k++) soh_logger_update(&lg, v, t, 1.0f, -1);
    CHECK(lg.state == SOH_TEST_WAITING_FOR_REST, "a long 1 A load disarms it");

    /* Too short a rest */
    soh_logger_init(&lg);
    for (int k = 0; k < 60 * BALANCE_TICK_HZ; k++) soh_logger_update(&lg, v, t, 0.0f, -1);
    soh_logger_update(&lg, v, t, 2.0f, -1);
    CHECK(lg.state == SOH_TEST_WAITING_FOR_REST, "1 min of rest isn't enough");

    /* A cell gets bypassed in the middle of a test */
    soh_logger_init(&lg);
    for (int k = 0; k < SOH_REST_MIN_S * BALANCE_TICK_HZ + 5; k++) soh_logger_update(&lg, v, t, 0.0f, -1);
    for (int k = 0; k < 100; k++) soh_logger_update(&lg, v, t, 2.0f, -1);
    soh_logger_update(&lg, v, t, 2.0f, 2);
    CHECK(lg.state == SOH_TEST_WAITING_FOR_REST, "bypass mid-test drops the test");
}

static void test_telemetry_ranges(void)
{
    printf("telemetry nulls out-of-range readings\n");
    char buf[TELEMETRY_MAX_FRAME];
    bms_t bms;
    bms_inputs_t in;
    balancer_t bal;
    balancer_init(&bal);
    boot(&bms, &in);
    in.cell_t[1] = -270.0f;   /* open thermistor */
    telemetry_snapshot_t s = { 1, 250, NULL, &bms, &in, &bal, { NAN, NAN, NAN, NAN } };
    size_t n = telemetry_build_frame(buf, sizeof buf, &s);
    CHECK(n > 0, "frame built");
    CHECK(strstr(buf, "-270") == NULL, "impossible temperature not sent");
    CHECK(strstr(buf, "\"src\"") == NULL, "no src tag on real hardware builds");
    CHECK(buf[n - 1] == '\n' && buf[n - 10] == '*', "ends in *CRC and newline");

    char tiny[64];
    CHECK(telemetry_build_frame(tiny, sizeof tiny, &s) == 0, "too-small buffer returns 0 instead of a broken frame");
}

int main(void)
{
    test_precheck();
    test_overtemp_break_before_make();
    test_spike_is_ignored();
    test_degraded_still_protects();
    test_overcurrent_both_ways();
    test_broken_sensor();
    test_two_cells_same_tick();
    test_shutdown_latches();
    test_precheck_current();
    test_cold_charge();
    test_balancing();
    test_crc();
    test_soh_logger();
    test_telemetry_ranges();
    write_frames();

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
