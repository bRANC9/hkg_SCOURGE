/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Battery-daemon status -> AA SENSOR vehicle snapshot.
 *
 * The Battery tab publishes the factory AppPHEVModel values to the Battery
 * daemon, and its GET /status carries the validated snapshot that the AA side
 * consumes.  This module is the seam between those two processes: it parses
 * only the flat, numeric status object the daemon writes, never performs I/O,
 * and refuses to invent a vehicle when the EV snapshot or its SoC is absent.
 *
 * The keys are intentionally narrow because the daemon owns the schema:
 *   ev_valid, ev_soc_permille, ev_capacity_wh
 * Range, max charge/discharge power and regen are not published by the daemon
 * yet, so this seam leaves them at the sensor encoder's unknown values instead
 * of pretending a zero came from the car.
 * Older daemons may omit ev_soc_permille; soc_valid + soc_pct is accepted as
 * a fallback, using the whole percent from the daemon's one-decimal field.
 */
#ifndef AA_VEHICLE_STATUS_H
#define AA_VEHICLE_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_sensor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_VEHICLE_STATUS_MAX_CAPACITY_WH 500000u

typedef enum {
    AA_VEHICLE_STATUS_OK = 0,
    AA_VEHICLE_STATUS_ERR_ARGUMENT = -1,
    AA_VEHICLE_STATUS_ERR_PARSE = -2,
    AA_VEHICLE_STATUS_ERR_INVALID = -3,
    AA_VEHICLE_STATUS_ERR_RANGE = -4
} aa_vehicle_status_result;

typedef struct {
    bool ev_valid;
    bool soc_known;
    int soc_permille;
    uint64_t capacity_wh;
    uint32_t range_m; /* 0 = not published by the daemon */
} aa_vehicle_status;

aa_vehicle_status_result aa_vehicle_status_parse(const char *json, size_t len,
                                                 aa_vehicle_status *out);

/* Convert a parsed status into the sensor encoder's snapshot.  Returns
 * AA_VEHICLE_STATUS_ERR_INVALID when the EV snapshot or its SoC is not usable,
 * and AA_VEHICLE_STATUS_ERR_RANGE when a value is outside the local bounds. */
aa_vehicle_status_result aa_vehicle_status_to_vehicle(const aa_vehicle_status *status,
                                                      aa_sensor_vehicle *vehicle);

/* As to_vehicle, but when the daemon published no usable capacity, fall back
 * to the verified profile's pack capacity (0 keeps the strict refusal). A
 * daemon-supplied capacity always wins over the fallback. */
aa_vehicle_status_result aa_vehicle_status_to_vehicle_fb(const aa_vehicle_status *status,
                                                      uint32_t fallback_capacity_wh,
                                                      aa_sensor_vehicle *vehicle);

const char *aa_vehicle_status_result_name(aa_vehicle_status_result result);

#ifdef __cplusplus
}
#endif

#endif /* AA_VEHICLE_STATUS_H */
