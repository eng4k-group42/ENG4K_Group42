/*
 * telemetry.c
 *
 * Missing readings go out as JSON null, never as a made-up number. That's
 * what the dashboard contract asks for, and it lets the SE side tell
 * "sensor not fitted" apart from "sensor reads 0". A reading outside the
 * range the contract allows (say -270 C from an open thermistor) also goes
 * out as null, so one bad sensor can't make the whole frame invalid. The
 * fault list still says what went wrong.
 *
 * State mapping (the contract only knows four states):
 *   PRECHECK, NORMAL           -> "NORMAL", or "BALANCING" if a channel is on
 *   FAULT_DETECTED, ISOLATING  -> "FAULT_DETECTED"
 *   DEGRADED_3S                -> "ISOLATED"
 *   SHUTDOWN                   -> "FAULT_DETECTED", plus a "SHUTDOWN" entry in faults
 * Ask the SE team to add a real SHUTDOWN state to the contract.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include "telemetry.h"

uint32_t crc32_ieee(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* Small helper so every append checks for overflow in one place. */
typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool overflow;
} writer_t;

static void put(writer_t *w, const char *fmt, ...)
{
    if (w->overflow) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(w->buf + w->len, w->cap - w->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= w->cap - w->len) {
        w->overflow = true;
        return;
    }
    w->len += (size_t)n;
}

/* Prints x, or null if it's missing or outside [lo, hi]. */
static void put_num(writer_t *w, float x, int decimals, float lo, float hi)
{
    if (isnan(x) || isinf(x) || x < lo || x > hi) {
        put(w, "null");
    } else {
        put(w, "%.*f", decimals, (double)x);
    }
}

static const char *state_name(const telemetry_snapshot_t *s)
{
    switch (s->bms->state) {
    case BMS_STATE_FAULT_DETECTED:
    case BMS_STATE_ISOLATING:
    case BMS_STATE_SHUTDOWN:
        return "FAULT_DETECTED";
    case BMS_STATE_DEGRADED_3S:
        return "ISOLATED";
    default:
        for (int k = 0; k < NUM_BALANCERS; k++) {
            if (s->bal->dir[k] != BAL_IDLE) {
                return "BALANCING";
            }
        }
        return "NORMAL";
    }
}

size_t telemetry_build_frame(char *buf, size_t buf_len, const telemetry_snapshot_t *s)
{
    writer_t w = { buf, buf_len, 0, false };
    const bms_t *bms = s->bms;
    const bms_inputs_t *in = s->in;

    put(&w, "{\"v\":0,\"seq\":%lu,\"mcu_ms\":%lu,",
        (unsigned long)s->seq, (unsigned long)s->mcu_ms);
    if (s->src) {
        put(&w, "\"src\":\"%s\",", s->src);
    }
    put(&w, "\"state\":\"%s\",", state_name(s));

    /* Pack voltage = sum of the cells still in the string. */
    float pack_v = 0.0f;
    int in_string = 0;
    for (int i = 0; i < NUM_CELLS; i++) {
        if (i != bms->bypassed_cell && bms->inline_on[i]) {
            pack_v += in->cell_v[i];   /* NaN spreads, which gives null below */
            in_string++;
        }
    }
    if (in_string == 0) {
        pack_v = NAN;   /* string is open (precheck or shutdown), so there's no pack voltage */
    }
    put(&w, "\"pack\":{\"v\":");
    put_num(&w, pack_v, 3, 0.0f, 25.0f);
    put(&w, ",\"i\":");
    put_num(&w, in->pack_i, 3, -200.0f, 200.0f);
    put(&w, ",\"soc\":null,\"soh\":null},");

    put(&w, "\"cells\":[");
    for (int i = 0; i < NUM_CELLS; i++) {
        const char *fault = bms_fault_name(bms->cell_fault[i]);
        put(&w, "%s{\"id\":%d,\"v\":", i ? "," : "", i + 1);
        put_num(&w, in->cell_v[i], 4, 0.0f, 5.5f);
        put(&w, ",\"t\":");
        put_num(&w, in->cell_t[i], 2, -55.0f, 150.0f);
        put(&w, ",\"soh\":");
        put_num(&w, s->cell_soh[i], 1, 0.0f, 100.0f);
        put(&w, ",\"bal\":%s,\"bypass\":%s,\"fault\":",
            balancer_cell_active(s->bal, i) ? "true" : "false",
            bms->bypass_on[i] ? "true" : "false");
        if (fault) {
            put(&w, "\"%s\"}", fault);
        } else {
            put(&w, "null}");
        }
    }
    put(&w, "],");

    put(&w, "\"faults\":[");
    bool first = true;
    for (int i = 0; i < NUM_CELLS; i++) {
        const char *fault = bms_fault_name(bms->cell_fault[i]);
        if (fault) {
            put(&w, "%s{\"type\":\"%s\",\"cell\":%d}", first ? "" : ",", fault, i + 1);
            first = false;
        }
    }
    const char *pack_fault = bms_fault_name(bms->pack_fault);
    if (pack_fault) {
        put(&w, "%s{\"type\":\"%s\",\"cell\":null}", first ? "" : ",", pack_fault);
        first = false;
    }
    if (bms->state == BMS_STATE_SHUTDOWN) {
        put(&w, "%s{\"type\":\"SHUTDOWN\",\"cell\":null}", first ? "" : ",");
    }
    put(&w, "]}");

    if (w.overflow) {
        return 0;
    }

    /* CRC covers the JSON bytes only, not the '*' */
    uint32_t crc = crc32_ieee(buf, w.len);
    put(&w, "*%08lX\n", (unsigned long)crc);
    return w.overflow ? 0 : w.len;
}
