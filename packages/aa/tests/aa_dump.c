/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Helper for the differential checks and for on-unit probes: prints the encoder
 * output the C codec really produces, so the official protobuf tooling can
 * decode it, parses an officially encoded message so our decoder can be compared
 * against it, and decodes a captured NAVIGATION or SENSOR payload into readable
 * fields.  This is a test tool, not part of the library.
 *
 * Modes:
 *   discovery-response            the ServiceDiscoveryResponse body (no message ID)
 *   ev-model [key=value ...]      the SensorEventIndication body with the EV model;
 *                                 soc= (permille), cap= (Wh), range= (m),
 *                                 charge= (W), discharge= (W), regen=0|1 override
 *                                 the built-in example, so the probe can be run
 *                                 with the numbers the car actually shows
 *   status [path]                 read a Battery daemon /status JSON (stdin when
 *                                 no path is given) and emit the EV model body
 *   gear                          the SensorEventIndication body with gear PARK
 *   parse-discovery               read a ServiceDiscoveryRequest body on stdin and
 *                                 print "device_name=<name>"
 *   nav-turn [hex]                decode a NavigationTurnEvent (0x8004) body
 *   nav-state [hex]               decode a NavigationState (0x8003) body
 *
 * The nav modes read the hex bytes from the second argument (spaces allowed) or,
 * when it is absent, from stdin as raw bytes - so a capture can be piped in.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/aa_channels.h"
#include "../src/aa_control.h"
#include "../src/aa_nav.h"
#include "../src/aa_sensor.h"
#include "../src/aa_vehicle_status.h"

#define AA_DUMP_MAX_INPUT 512u

static void write_bytes(const uint8_t *data, size_t len)
{
    if (len != 0u)
        (void)fwrite(data, 1u, len, stdout);
}

static int mode_discovery_response(void)
{
    aa_control control;
    aa_control_out out;
    aa_control_reset(&control, 1u, 0u);
    if (aa_control_start(&control, &out) != AA_CONTROL_OK)
        return 1;

    /* major 1, minor 0, status MATCH */
    const uint8_t version[6] = {0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u};
    if (aa_control_on_message(&control, AA_CHANNEL_CONTROL, AA_CONTROL_VERSION_RESPONSE, version,
                              sizeof version, &out) != AA_CONTROL_OK)
        return 1;
    if (aa_control_on_tls_established(&control, &out) != AA_CONTROL_OK)
        return 1;

    const uint8_t discovery[] = {0x22u, 0x05u, 'P', 'h', 'o', 'n', 'e'};
    if (aa_control_on_message(&control, AA_CHANNEL_CONTROL,
                              AA_CONTROL_SERVICE_DISCOVERY_REQUEST, discovery, sizeof discovery,
                              &out) != AA_CONTROL_OK)
        return 1;
    if (out.payload_len < 2u)
        return 1;

    write_bytes(out.payload + 2u, out.payload_len - 2u);
    return 0;
}

static aa_sensor_vehicle fixed_vehicle(void)
{
    aa_sensor_vehicle vehicle;
    memset(&vehicle, 0, sizeof vehicle);
    vehicle.valid = true;
    vehicle.soc_permille = 505u;
    vehicle.capacity_wh = 80000u;
    vehicle.range_m = 300000u;
    vehicle.max_charge_power_w = 150000;
    vehicle.max_discharge_power_w = 150000;
    vehicle.regen_capable = true;
    return vehicle;
}

/* key=value arguments let the same binary be the on-unit probe: the caller
 * passes the values the car reports instead of the built-in example. */
static void parse_vehicle(int argc, char **argv, aa_sensor_vehicle *vehicle)
{
    for (int i = 2; i < argc; i++) {
        const char *arg = argv[i];
        const char *eq = strchr(arg, '=');

        if (eq == NULL) {
            (void)fprintf(stderr, "not a key=value argument: %s\n", arg);
            continue;
        }

        const size_t key_len = (size_t)(eq - arg);
        const long long value = strtoll(eq + 1, NULL, 10);

        if (key_len == 3u && strncmp(arg, "soc", key_len) == 0) {
            vehicle->soc_permille = (uint16_t)(value < 0 ? 0 : value > 1000 ? 1000 : value);
        } else if (key_len == 3u && strncmp(arg, "cap", key_len) == 0) {
            vehicle->capacity_wh = (uint32_t)(value < 0 ? 0 : value);
        } else if (key_len == 5u && strncmp(arg, "range", key_len) == 0) {
            vehicle->range_m = (uint32_t)(value < 0 ? 0 : value);
        } else if (key_len == 6u && strncmp(arg, "charge", key_len) == 0) {
            vehicle->max_charge_power_w = (int32_t)value;
        } else if (key_len == 9u && strncmp(arg, "discharge", key_len) == 0) {
            vehicle->max_discharge_power_w = (int32_t)value;
        } else if (key_len == 5u && strncmp(arg, "regen", key_len) == 0) {
            vehicle->regen_capable = value != 0;
        } else {
            (void)fprintf(stderr, "unknown key: %.*s\n", (int)key_len, arg);
        }
    }
}

static int mode_ev_model(int argc, char **argv)
{
    aa_sensor_vehicle vehicle = fixed_vehicle();
    uint8_t payload[AA_SENSOR_MAX_PAYLOAD];
    size_t payload_len = 0u;

    parse_vehicle(argc, argv, &vehicle);

    if (aa_sensor_encode_ev_energy(&vehicle, payload, sizeof payload, &payload_len) != AA_SENSOR_OK)
        return 1;
    if (payload_len < 2u)
        return 1;
    write_bytes(payload + 2u, payload_len - 2u);
    return 0;
}

static size_t read_all(FILE *stream, char *out, size_t cap)
{
    if (stream == NULL || out == NULL || cap == 0u)
        return 0u;
    size_t used = 0u;
    while (used + 1u < cap) {
        const size_t got = fread(out + used, 1u, cap - used - 1u, stream);
        used += got;
        if (got == 0u)
            break;
    }
    out[used] = '\0';
    return used;
}

static int mode_status(const char *path)
{
    char json[8192];
    FILE *stream = stdin;
    if (path != NULL) {
        stream = fopen(path, "rb");
        if (stream == NULL) {
            (void)fprintf(stderr, "cannot open %s\n", path);
            return 1;
        }
    }
    const size_t len = read_all(stream, json, sizeof json);
    if (stream != stdin)
        (void)fclose(stream);

    aa_vehicle_status status;
    aa_sensor_vehicle vehicle;
    const aa_vehicle_status_result parsed =
        aa_vehicle_status_parse(json, len, &status);
    if (parsed != AA_VEHICLE_STATUS_OK) {
        (void)fprintf(stderr, "status parse: %s\n",
                      aa_vehicle_status_result_name(parsed));
        return 1;
    }
    const aa_vehicle_status_result converted =
        aa_vehicle_status_to_vehicle(&status, &vehicle);
    if (converted != AA_VEHICLE_STATUS_OK) {
        (void)fprintf(stderr, "status vehicle: %s\n",
                      aa_vehicle_status_result_name(converted));
        return 1;
    }

    uint8_t payload[AA_SENSOR_MAX_PAYLOAD];
    size_t payload_len = 0u;
    if (aa_sensor_encode_ev_energy(&vehicle, payload, sizeof payload, &payload_len) !=
            AA_SENSOR_OK ||
        payload_len < 2u)
        return 1;
    write_bytes(payload + 2u, payload_len - 2u);
    return 0;
}

static int mode_gear(void)
{
    uint8_t payload[AA_SENSOR_MAX_PAYLOAD];
    size_t payload_len = 0u;
    if (aa_sensor_encode_value(AA_SENSOR_VALUE_GEAR, 101, payload, sizeof payload, &payload_len) !=
        AA_SENSOR_OK)
        return 1;
    if (payload_len < 2u)
        return 1;
    write_bytes(payload + 2u, payload_len - 2u);
    return 0;
}

static int mode_parse_discovery(void)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = fread(body, 1u, sizeof body, stdin);

    aa_control control;
    aa_control_out out;
    aa_control_reset(&control, 1u, 0u);
    if (aa_control_start(&control, &out) != AA_CONTROL_OK)
        return 1;
    const uint8_t version[6] = {0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u};
    if (aa_control_on_message(&control, AA_CHANNEL_CONTROL, AA_CONTROL_VERSION_RESPONSE, version,
                              sizeof version, &out) != AA_CONTROL_OK)
        return 1;
    if (aa_control_on_tls_established(&control, &out) != AA_CONTROL_OK)
        return 1;
    if (aa_control_on_message(&control, AA_CHANNEL_CONTROL,
                              AA_CONTROL_SERVICE_DISCOVERY_REQUEST, body, body_len,
                              &out) != AA_CONTROL_OK)
        return 1;

    (void)printf("device_name=%s\n", control.device_name);
    return 0;
}

/* Hex text (spaces allowed) or raw bytes on stdin. */
static size_t read_payload(const char *hex, uint8_t *out, size_t cap)
{
    if (hex == NULL)
        return fread(out, 1u, cap, stdin);

    size_t count = 0u;
    for (size_t i = 0u; hex[i] != '\0'; i++) {
        unsigned value = 0u;

        if (hex[i] == ' ' || hex[i] == ':')
            continue;
        if (sscanf(hex + i, "%2x", &value) != 1 || count >= cap)
            return 0u;
        out[count++] = (uint8_t)value;
        i++;
    }
    return count;
}

static int mode_nav_turn(const char *hex)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = read_payload(hex, body, sizeof body);
    aa_nav_turn turn;

    if (aa_nav_decode_turn_event(body, body_len, &turn) != AA_NAV_OK) {
        (void)fprintf(stderr, "not a NavigationTurnEvent body\n");
        return 1;
    }

    if (turn.has_road_name)
        (void)printf("road_name=%s\n", turn.road_name);
    if (turn.has_maneuver)
        (void)printf("maneuver=%u(%s)\n", turn.maneuver, aa_nav_maneuver_name(turn.maneuver));
    if (turn.has_side)
        (void)printf("side=%u(%s)\n", turn.side, aa_nav_side_name(turn.side));
    if (turn.has_distance)
        (void)printf("distance_meters=%lld\n", (long long)turn.distance_meters);
    if (turn.has_unit)
        (void)printf("unit=%u(%s)\n", turn.unit, aa_nav_unit_name(turn.unit));
    if (turn.has_icon)
        (void)printf("icon_bytes=%zu\n", turn.icon_len);
    return 0;
}

static int mode_nav_notification(const char *hex)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = read_payload(hex, body, sizeof body);
    aa_nav_notification notification;

    if (aa_nav_decode_notification(body, body_len, &notification) != AA_NAV_OK) {
        (void)fprintf(stderr, "not a NavigationNotification body\n");
        return 1;
    }
    if (notification.has_maneuver)
        (void)printf("maneuver=%u(%s)\n", notification.maneuver,
                     aa_nav_maneuver_name(notification.maneuver));
    if (notification.has_road_name)
        (void)printf("road_name=%s\n", notification.road_name);
    if (notification.has_destination_name)
        (void)printf("destination_name=%s\n", notification.destination_name);
    return 0;
}

static int mode_nav_legacy(const char *hex)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = read_payload(hex, body, sizeof body);
    aa_nav_legacy_turn legacy;

    if (aa_nav_decode_legacy_turn(body, body_len, &legacy) != AA_NAV_OK) {
        (void)fprintf(stderr, "not a LegacyNavigationTurnEvent body\n");
        return 1;
    }
    if (legacy.has_distance)
        (void)printf("distance_meters=%lld\n", (long long)legacy.distance_meters);
    if (legacy.has_time)
        (void)printf("time_seconds=%lld\n", (long long)legacy.time_seconds);
    if (legacy.time_absent_sentinel)
        (void)printf("time=absent(-1 sentinel)\n");
    return 0;
}

static int mode_nav_distance(const char *hex)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = read_payload(hex, body, sizeof body);
    aa_nav_distance_event event;

    if (aa_nav_decode_distance_event(body, body_len, &event) != AA_NAV_OK) {
        (void)fprintf(stderr, "not a NavigationNextTurnDistanceEvent body\n");
        return 1;
    }
    if (event.has_step_distance)
        (void)printf("step_distance_meters=%lld\n", (long long)event.step_distance_meters);
    if (event.has_destination_distance)
        (void)printf("destination_distance_meters=%lld\n",
                     (long long)event.destination_distance_meters);
    if (event.has_eta_text)
        (void)printf("eta=%s\n", event.eta_text);
    if (event.has_remaining_seconds)
        (void)printf("remaining_seconds=%lld\n", (long long)event.remaining_seconds);
    return 0;
}

static int mode_nav_state(const char *hex)
{
    uint8_t body[AA_DUMP_MAX_INPUT];
    const size_t body_len = read_payload(hex, body, sizeof body);
    aa_nav_state state;

    if (aa_nav_decode_state(body, body_len, &state) != AA_NAV_OK) {
        (void)fprintf(stderr, "not a NavigationState body\n");
        return 1;
    }
    if (state.has_state)
        (void)printf("state=%u(%s)\n", state.state, aa_nav_state_name(state.state));
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : NULL;
    const char *hex = argc > 2 ? argv[2] : NULL;

    if (mode == NULL || strcmp(mode, "--help") == 0) {
        (void)fprintf(stderr,
                      "usage: aa_dump discovery-response|ev-model [k=v ...]|status [path]|gear|"
                      "parse-discovery|nav-turn [hex]|nav-state [hex]|nav-legacy [hex]|"
                      "nav-distance [hex]|nav-notification [hex]\n");
        return 0;
    }
    if (strcmp(mode, "discovery-response") == 0)
        return mode_discovery_response();
    if (strcmp(mode, "ev-model") == 0)
        return mode_ev_model(argc, argv);
    if (strcmp(mode, "status") == 0) {
        if (hex != NULL && strcmp(hex, "--help") == 0) {
            (void)fprintf(stderr, "usage: aa_dump status [path]\n");
            return 0;
        }
        return mode_status(hex);
    }
    if (strcmp(mode, "gear") == 0)
        return mode_gear();
    if (strcmp(mode, "parse-discovery") == 0)
        return mode_parse_discovery();
    if (strcmp(mode, "nav-turn") == 0)
        return mode_nav_turn(hex);
    if (strcmp(mode, "nav-state") == 0)
        return mode_nav_state(hex);
    if (strcmp(mode, "nav-notification") == 0)
        return mode_nav_notification(hex);
    if (strcmp(mode, "nav-legacy") == 0)
        return mode_nav_legacy(hex);
    if (strcmp(mode, "nav-distance") == 0)
        return mode_nav_distance(hex);
    (void)fprintf(stderr, "unknown mode: %s\n", mode);
    return 2;
}
