/*
 * telemetry.h
 *
 * Builds one frame in the format from dashboard/docs/TELEMETRY_CONTRACT.md
 * (schema v0):
 *
 *   <compact JSON>*<CRC-32 as 8 uppercase hex digits>\n
 *
 * Plain C (only snprintf), so the laptop tests can check the frames against
 * the dashboard's own Python parser.
 */
#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <stddef.h>
#include <stdint.h>
#include "fault_state_machine.h"
#include "balancing.h"

#define TELEMETRY_MAX_FRAME 1024   /* a full frame is about 600 bytes */

typedef struct {
    uint32_t seq;
    uint32_t mcu_ms;
    const char *src;            /* "SIM" for simulated builds, NULL on real hardware */
    const bms_t *bms;
    const bms_inputs_t *in;
    const balancer_t *bal;
    float cell_soh[NUM_CELLS];  /* NAN until a SoH test has run */
} telemetry_snapshot_t;

/* zlib / IEEE CRC-32. crc32_ieee("123456789", 9) == 0xCBF43926. */
uint32_t crc32_ieee(const void *data, size_t len);

/* Writes a full frame including "*CRC\n" into buf. Returns its length,
 * or 0 if buf was too small. */
size_t telemetry_build_frame(char *buf, size_t buf_len, const telemetry_snapshot_t *s);

#endif /* TELEMETRY_H */
