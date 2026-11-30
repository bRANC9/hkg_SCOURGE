/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Standalone tests for the Battery /status -> AA vehicle seam: the published
 * EV snapshot, the legacy soc_pct fallback, stale/missing EV data, and the
 * range gates that keep a fabricated vehicle off the sensor channel.
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_sensor.h"
#include "../src/aa_vehicle_status.h"

static int g_failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static void test_full_status(void)
{
    static const char json[] =
        "{\"ok\":true,\"soc_pct\":64.0,\"soc_valid\":true,"
        "\"ev_valid\":true,\"ev_age_ms\":120,\"ev_soc_permille\":640,"
        "\"ev_capacity_wh\":80000,\"ev_power_w\":12000,"
        "\"ev_range_m\":320000,\"ev_max_charge_w\":150000,"
        "\"ev_max_discharge_w\":150000,\"ev_regen\":true}\n";
    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;

    check("parse", aa_vehicle_status_parse(json, sizeof json - 1u, &status) ==
                       AA_VEHICLE_STATUS_OK);
    check("ev valid", status.ev_valid);
    check("soc", status.soc_known && status.soc_permille == 640);
    check("capacity", status.capacity_wh == 80000u);
    check("range", status.range_m == 320000u);
    check("charge", status.max_charge_power_w == 150000);
    check("discharge", status.max_discharge_power_w == 150000);
    check("regen", status.regen_capable);
    check("to vehicle", aa_vehicle_status_to_vehicle(&status, &vehicle) ==
                            AA_VEHICLE_STATUS_OK);
    check("vehicle valid", vehicle.valid);
    check("vehicle soc", vehicle.soc_permille == 640u);
    check("remaining wh", aa_sensor_remaining_wh(&vehicle) == 51200);
}

static void test_legacy_soc_fallback(void)
{
    static const char json[] =
        "{\"soc_pct\":64.5,\"soc_valid\":true,\"ev_valid\":true,"
        "\"ev_capacity_wh\":80000}";
    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;

    check("legacy parse", aa_vehicle_status_parse(json, sizeof json - 1u, &status) ==
                             AA_VEHICLE_STATUS_OK);
    check("legacy soc", status.soc_known && status.soc_permille == 640);
    check("legacy vehicle", aa_vehicle_status_to_vehicle(&status, &vehicle) ==
                                AA_VEHICLE_STATUS_OK);
    check("legacy remaining", aa_sensor_remaining_wh(&vehicle) == 51200);
}

static void test_missing_ev(void)
{
    static const char json[] = "{\"ok\":true,\"soc_pct\":64.0,\"soc_valid\":true}";
    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;

    check("missing parse", aa_vehicle_status_parse(json, sizeof json - 1u, &status) ==
                               AA_VEHICLE_STATUS_OK);
    check("missing invalid", !status.ev_valid);
    check("missing to vehicle", aa_vehicle_status_to_vehicle(&status, &vehicle) ==
                                    AA_VEHICLE_STATUS_ERR_INVALID);
}

static void test_missing_soc(void)
{
    static const char json[] = "{\"ev_valid\":true,\"ev_capacity_wh\":80000}";
    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;

    check("nosoc parse", aa_vehicle_status_parse(json, sizeof json - 1u, &status) ==
                           AA_VEHICLE_STATUS_OK);
    check("nosoc known", !status.soc_known);
    check("nosoc rejected", aa_vehicle_status_to_vehicle(&status, &vehicle) ==
                                AA_VEHICLE_STATUS_ERR_INVALID);
}

static void test_bounds(void)
{
    static const char json[] =
        "{\"ev_valid\":true,\"ev_soc_permille\":500,\"ev_capacity_wh\":600000}";
    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;

    check("bounds parse", aa_vehicle_status_parse(json, sizeof json - 1u, &status) ==
                            AA_VEHICLE_STATUS_OK);
    check("bounds soc", status.soc_known && status.soc_permille == 500);
    check("bounds capacity", status.capacity_wh == 600000u);
    check("bounds rejected", aa_vehicle_status_to_vehicle(&status, &vehicle) ==
                                AA_VEHICLE_STATUS_ERR_RANGE);
}

static void test_malformed(void)
{
    aa_vehicle_status status;
    check("null", aa_vehicle_status_parse(NULL, 0u, &status) ==
                      AA_VEHICLE_STATUS_ERR_ARGUMENT);
    check("empty", aa_vehicle_status_parse("", 0u, &status) == AA_VEHICLE_STATUS_OK);
    check("empty invalid", !status.ev_valid && !status.soc_known);
    check("result names", strcmp(aa_vehicle_status_result_name(AA_VEHICLE_STATUS_ERR_RANGE),
                                 "range") == 0);
}

int main(void)
{
    test_full_status();
    test_legacy_soc_fallback();
    test_missing_ev();
    test_missing_soc();
    test_bounds();
    test_malformed();

    if (g_failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("aa_vehicle_status: all checks passed\n");
    return 0;
}
