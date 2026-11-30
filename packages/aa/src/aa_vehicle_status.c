/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Flat Battery /status parser.  See aa_vehicle_status.h for the schema and the
 * refusal policy.  No allocation, no I/O, no logging.
 */
#include "aa_vehicle_status.h"

#include <string.h>

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
        p++;
    return p;
}

static bool find_key(const char *json, size_t len, const char *key, const char **value)
{
    if (json == NULL || key == NULL || value == NULL)
        return false;

    const char *end = json + len;
    const size_t key_len = strlen(key);
    if (key_len == 0u || key_len > len)
        return false;

    for (const char *p = json; p + key_len + 2u <= end; p++) {
        if (*p != '"' || memcmp(p + 1u, key, key_len) != 0 || p[1u + key_len] != '"')
            continue;
        const char *v = skip_ws(p + key_len + 2u, end);
        if (v >= end || *v != ':')
            continue;
        v = skip_ws(v + 1u, end);
        if (v >= end)
            continue;
        *value = v;
        return true;
    }
    return false;
}

static bool parse_i64(const char *p, const char *end, long long *out, const char **after)
{
    if (p == NULL || out == NULL || p >= end)
        return false;
    bool negative = false;
    if (*p == '-') {
        negative = true;
        p++;
    }
    if (p >= end || *p < '0' || *p > '9')
        return false;
    long long value = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        if (value > (9223372036854775807LL - (*p - '0')) / 10LL)
            return false;
        value = value * 10LL + (*p - '0');
        p++;
    }
    *out = negative ? -value : value;
    if (after != NULL)
        *after = p;
    return true;
}

static bool parse_number(const char *json, size_t len, const char *key, long long *out)
{
    const char *p = NULL;
    if (!find_key(json, len, key, &p))
        return false;
    const char *end = json + len;
    const char *after = NULL;
    if (!parse_i64(p, end, out, &after))
        return false;
    /* The daemon formats soc_pct with one decimal; the EV permille is
     * authoritative, so a legacy fallback only needs the whole percent. */
    if (after < end && *after == '.') {
        after++;
        while (after < end && *after >= '0' && *after <= '9')
            after++;
    }
    after = skip_ws(after, end);
    return after >= end || *after == ',' || *after == '}';
}

static bool parse_bool_value(const char *json, size_t len, const char *key, bool *out)
{
    const char *p = NULL;
    if (!find_key(json, len, key, &p))
        return false;
    const char *end = json + len;
    if (p + 4u <= end && memcmp(p, "true", 4u) == 0) {
        *out = true;
        return true;
    }
    if (p + 5u <= end && memcmp(p, "false", 5u) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static int32_t clamp_i32(long long value)
{
    if (value < 0)
        return -1;
    if (value > 2147483647LL)
        return 2147483647;
    return (int32_t)value;
}

aa_vehicle_status_result aa_vehicle_status_parse(const char *json, size_t len,
                                                 aa_vehicle_status *out)
{
    if (json == NULL || out == NULL)
        return AA_VEHICLE_STATUS_ERR_ARGUMENT;
    memset(out, 0, sizeof *out);
    out->soc_permille = -1;
    out->max_charge_power_w = -1;
    out->max_discharge_power_w = -1;

    if (!parse_bool_value(json, len, "ev_valid", &out->ev_valid)) {
        /* An old daemon without the EV block is still a valid status document;
         * it simply has no vehicle snapshot to offer. */
        out->ev_valid = false;
    }

    long long value = 0;
    if (parse_number(json, len, "ev_soc_permille", &value) && value >= 0 && value <= 1000) {
        out->soc_permille = (int)value;
        out->soc_known = true;
    } else {
        bool soc_valid = false;
        long long pct = 0;
        if (parse_bool_value(json, len, "soc_valid", &soc_valid) && soc_valid &&
            parse_number(json, len, "soc_pct", &pct) && pct >= 0 && pct <= 100) {
            out->soc_permille = (int)(pct * 10);
            out->soc_known = true;
        }
    }

    if (parse_number(json, len, "ev_capacity_wh", &value) && value > 0)
        out->capacity_wh = (uint32_t)value;
    if (parse_number(json, len, "ev_range_m", &value) && value > 0)
        out->range_m = (uint32_t)value;
    if (parse_number(json, len, "ev_max_charge_w", &value))
        out->max_charge_power_w = clamp_i32(value);
    if (parse_number(json, len, "ev_max_discharge_w", &value))
        out->max_discharge_power_w = clamp_i32(value);
    (void)parse_bool_value(json, len, "ev_regen", &out->regen_capable);

    return AA_VEHICLE_STATUS_OK;
}

aa_vehicle_status_result aa_vehicle_status_to_vehicle(const aa_vehicle_status *status,
                                                      aa_sensor_vehicle *vehicle)
{
    if (status == NULL || vehicle == NULL)
        return AA_VEHICLE_STATUS_ERR_ARGUMENT;
    memset(vehicle, 0, sizeof *vehicle);
    if (!status->ev_valid || !status->soc_known)
        return AA_VEHICLE_STATUS_ERR_INVALID;
    if (status->soc_permille < 0 || status->soc_permille > 1000 ||
        status->capacity_wh == 0u || status->capacity_wh > AA_VEHICLE_STATUS_MAX_CAPACITY_WH)
        return AA_VEHICLE_STATUS_ERR_RANGE;

    vehicle->valid = true;
    vehicle->soc_permille = (uint16_t)status->soc_permille;
    vehicle->capacity_wh = status->capacity_wh;
    vehicle->range_m = status->range_m;
    vehicle->max_charge_power_w = status->max_charge_power_w;
    vehicle->max_discharge_power_w = status->max_discharge_power_w;
    vehicle->regen_capable = status->regen_capable;
    return AA_VEHICLE_STATUS_OK;
}

const char *aa_vehicle_status_result_name(aa_vehicle_status_result result)
{
    switch (result) {
    case AA_VEHICLE_STATUS_OK:
        return "ok";
    case AA_VEHICLE_STATUS_ERR_ARGUMENT:
        return "argument";
    case AA_VEHICLE_STATUS_ERR_PARSE:
        return "parse";
    case AA_VEHICLE_STATUS_ERR_INVALID:
        return "invalid";
    case AA_VEHICLE_STATUS_ERR_RANGE:
        return "range";
    }
    return "unknown";
}
