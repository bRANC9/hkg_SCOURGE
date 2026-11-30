/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Standalone tests for the NAVIGATION channel: the flat turn event the phone
 * sends ~1 Hz, the session state, and the enum names.  No phone, no car.
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_nav.h"

static int g_failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static size_t hex_to_bytes(const char *hex, uint8_t *out, size_t cap)
{
    const size_t hex_len = strlen(hex);
    size_t count = 0u;
    size_t i = 0u;

    while (i < hex_len) {
        unsigned value = 0u;

        if (hex[i] == ' ') {
            i++;
            continue;
        }
        if (sscanf(hex + i, "%2x", &value) != 1 || count >= cap)
            return 0u;
        out[count++] = (uint8_t)value;
        i += 2u;
    }
    return count;
}

static aa_nav_turn example_turn(void)
{
    aa_nav_turn turn;

    memset(&turn, 0, sizeof turn);
    turn.has_road_name = true;
    strcpy(turn.road_name, "Interstate 5 N");
    turn.has_maneuver = true;
    turn.maneuver = 8u; /* TURN_NORMAL_RIGHT */
    turn.has_side = true;
    turn.side = 2u; /* right, as the reference's DHU example pairs it */
    turn.has_distance = true;
    turn.distance_meters = 450;
    turn.has_unit = true;
    turn.unit = 1u; /* metres */
    return turn;
}

static void test_turn_event(void)
{
    const aa_nav_turn turn = example_turn();
    uint8_t body[128];
    size_t body_len = 0u;
    aa_nav_turn parsed;

    check("encode",
          aa_nav_encode_turn_event(&turn, body, sizeof body, &body_len) == AA_NAV_OK &&
              body_len == 25u);
    check("encode vector",
          body_len == 25u &&
              memcmp(body, "\x0a\x0eInterstate 5 N\x10\x08\x18\x02\x28\xc2\x03\x30\x01", 25u) ==
                  0);

    check("decode", aa_nav_decode_turn_event(body, body_len, &parsed) == AA_NAV_OK);
    check("road name kept", parsed.has_road_name && strcmp(parsed.road_name, "Interstate 5 N") == 0);
    check("maneuver kept", parsed.has_maneuver && parsed.maneuver == 8u);
    check("side kept", parsed.has_side && parsed.side == 2u);
    check("distance kept", parsed.has_distance && parsed.distance_meters == 450);
    check("unit kept", parsed.has_unit && parsed.unit == 1u);
    check("no icon claimed", !parsed.has_icon);

    /* Absent fields stay absent: a missing distance is not a distance of zero. */
    {
        uint8_t minimal[8];
        const size_t minimal_len = hex_to_bytes("10 08", minimal, sizeof minimal);
        aa_nav_turn sparse;

        check("sparse decode", aa_nav_decode_turn_event(minimal, minimal_len, &sparse) == AA_NAV_OK);
        check("sparse keeps only what arrived",
              sparse.has_maneuver && sparse.maneuver == 8u && !sparse.has_road_name &&
                  !sparse.has_distance && !sparse.has_unit && !sparse.has_side);
    }

    /* The legacy image field is decoded for its presence and size only. */
    {
        uint8_t with_icon[32];
        const size_t with_icon_len =
            hex_to_bytes("2203 414243 1008", with_icon, sizeof with_icon);
        aa_nav_turn icon_turn;

        check("icon decoded",
              aa_nav_decode_turn_event(with_icon, with_icon_len, &icon_turn) == AA_NAV_OK &&
                  icon_turn.has_icon && icon_turn.icon_len == 3u && icon_turn.maneuver == 8u);
    }

    /* Unknown fields are skipped, not fatal. */
    {
        uint8_t extra[16];
        const size_t extra_len = hex_to_bytes("10 08 78 01", extra, sizeof extra);
        aa_nav_turn skip;

        check("unknown field skipped",
              aa_nav_decode_turn_event(extra, extra_len, &skip) == AA_NAV_OK && skip.maneuver == 8u);
    }

    /* Wrong wire type for a known field is a parse error, not a guess. */
    {
        uint8_t wrong[8];
        const size_t wrong_len = hex_to_bytes("0d 01020304", wrong, sizeof wrong);
        aa_nav_turn bad;

        check("wrong wire type refused",
              aa_nav_decode_turn_event(wrong, wrong_len, &bad) == AA_NAV_ERR_FIELD);
    }

    check("null body refused", aa_nav_decode_turn_event(NULL, 4u, &parsed) == AA_NAV_ERR_ARGUMENT);
    check("null turn refused", aa_nav_decode_turn_event(NULL, 0u, NULL) == AA_NAV_ERR_ARGUMENT);
    check("empty body is an empty turn",
          aa_nav_decode_turn_event(NULL, 0u, &parsed) == AA_NAV_OK && !parsed.has_road_name);

    {
        uint8_t tiny[4];

        check("small buffer refused",
              aa_nav_encode_turn_event(&turn, tiny, sizeof tiny, &body_len) == AA_NAV_ERR_BUFFER);
    }
}

static void test_state(void)
{
    aa_nav_state state;
    uint8_t body[16];
    size_t body_len = 0u;
    aa_nav_state parsed;

    memset(&state, 0, sizeof state);
    state.has_state = true;
    state.state = AA_NAV_STATE_ACTIVE;

    check("state encode",
          aa_nav_encode_state(&state, body, sizeof body, &body_len) == AA_NAV_OK && body_len == 2u &&
              body[0] == 0x08u && body[1] == 0x01u);
    check("state decode",
          aa_nav_decode_state(body, body_len, &parsed) == AA_NAV_OK && parsed.has_state &&
              parsed.state == AA_NAV_STATE_ACTIVE);

    state.state = AA_NAV_STATE_REROUTING;
    check("rerouting encode",
          aa_nav_encode_state(&state, body, sizeof body, &body_len) == AA_NAV_OK &&
              aa_nav_decode_state(body, body_len, &parsed) == AA_NAV_OK &&
              parsed.state == AA_NAV_STATE_REROUTING);

    check("empty state",
          aa_nav_decode_state(NULL, 0u, &parsed) == AA_NAV_OK && !parsed.has_state);
}

static void test_legacy_turn(void)
{
    uint8_t body[64];
    size_t body_len;
    aa_nav_legacy_turn legacy;

    body_len = hex_to_bytes("08 c2 03", body, sizeof body);
    check("legacy distance",
          aa_nav_decode_legacy_turn(body, body_len, &legacy) == AA_NAV_OK &&
              legacy.has_distance && legacy.distance_meters == 450 && !legacy.has_time);

    /* The reference bug this guards: int64 -1 for the optional time must not
     * discard the valid distance beside it. */
    body_len = hex_to_bytes("08 c2 03 10 ff ff ff ff ff ff ff ff ff 01", body, sizeof body);
    check("legacy -1 time keeps the distance",
          aa_nav_decode_legacy_turn(body, body_len, &legacy) == AA_NAV_OK &&
              legacy.has_distance && legacy.distance_meters == 450 && !legacy.has_time &&
              legacy.time_absent_sentinel);

    body_len = hex_to_bytes("08 c2 03 10 2a", body, sizeof body);
    check("legacy time kept",
          aa_nav_decode_legacy_turn(body, body_len, &legacy) == AA_NAV_OK && legacy.has_time &&
              legacy.time_seconds == 42 && !legacy.time_absent_sentinel);

    check("legacy empty",
          aa_nav_decode_legacy_turn(NULL, 0u, &legacy) == AA_NAV_OK && !legacy.has_distance);
}

static void test_distance_event(void)
{
    uint8_t body[128];
    size_t body_len;
    aa_nav_distance_event event;

    /* step distance 450, destination 2024 m, local ETA "18:46", 42 s left */
    body_len = hex_to_bytes(
        "0a 03 08 c2 03 "
        "12 0e 0a 03 08 e8 0f 12 05 31 38 3a 34 36 18 2a",
        body, sizeof body);
    check("distance event decodes",
          aa_nav_decode_distance_event(body, body_len, &event) == AA_NAV_OK);
    check("step distance", event.has_step_distance && event.step_distance_meters == 450);
    check("destination distance",
          event.has_destination_distance && event.destination_distance_meters == 2024);
    check("eta text", event.has_eta_text && strcmp(event.eta_text, "18:46") == 0);
    check("remaining seconds", event.has_remaining_seconds && event.remaining_seconds == 42);

    /* Two destination items: the last one is the final destination. */
    body_len = hex_to_bytes(
        "12 0e 0a 03 08 e8 07 12 05 31 38 3a 34 36 18 2a "
        "12 0e 0a 03 08 d0 0f 12 05 31 39 3a 30 31 18 3c",
        body, sizeof body);
    check("last destination wins",
          aa_nav_decode_distance_event(body, body_len, &event) == AA_NAV_OK &&
              event.has_destination_distance && event.destination_distance_meters == 2000 &&
              event.remaining_seconds == 60 && strcmp(event.eta_text, "19:01") == 0);

    /* A negative remaining time is absent, not a value. */
    body_len = hex_to_bytes("12 10 0a 03 08 e8 0f 18 ff ff ff ff ff ff ff ff ff 01", body,
                            sizeof body);
    check("negative remaining seconds are absent",
          aa_nav_decode_distance_event(body, body_len, &event) == AA_NAV_OK &&
              event.has_destination_distance && !event.has_remaining_seconds);

    check("distance event empty",
          aa_nav_decode_distance_event(NULL, 0u, &event) == AA_NAV_OK && !event.has_step_distance);
}

static void test_notification(void)
{
    uint8_t body[128];
    aa_nav_notification notification;
    size_t len = hex_to_bytes(
        "0a 0c 0a 02 08 08 12 06 0a 04 4d 61 69 6e "
        "12 09 0a 07 41 69 72 70 6f 72 74 78 01",
        body, sizeof body);

    check("notification decodes",
          aa_nav_decode_notification(body, len, &notification) == AA_NAV_OK);
    check("notification first maneuver",
          notification.has_maneuver && notification.maneuver == 8u);
    check("notification instruction street",
          notification.has_road_name && strcmp(notification.road_name, "Main") == 0);
    check("notification destination",
          notification.has_destination_name &&
              strcmp(notification.destination_name, "Airport") == 0);

    /* If the preferred instruction path is absent, use the source-backed
     * 1->4->1 road fallback. */
    len = hex_to_bytes("0a 0b 0a 02 08 08 22 05 0a 03 4f 61 6b", body, sizeof body);
    check("notification road fallback",
          aa_nav_decode_notification(body, len, &notification) == AA_NAV_OK &&
              notification.has_maneuver && notification.maneuver == 8u &&
              notification.has_road_name && strcmp(notification.road_name, "Oak") == 0 &&
              !notification.has_destination_name);

    /* If both paths exist, instruction text has priority over road fallback. */
    len = hex_to_bytes(
        "0a 13 0a 02 08 08 12 06 0a 04 4d 61 69 6e 22 05 0a 03 4f 61 6b",
        body, sizeof body);
    check("notification preferred road wins",
          aa_nav_decode_notification(body, len, &notification) == AA_NAV_OK &&
              strcmp(notification.road_name, "Main") == 0);

    /* A truncated nested message fails closed instead of returning partial data. */
    len = hex_to_bytes("0a 04 0a 05 08 08", body, sizeof body);
    check("notification truncated nested field",
          aa_nav_decode_notification(body, len, &notification) == AA_NAV_ERR_FIELD);
    check("notification empty", aa_nav_decode_notification(NULL, 0u, &notification) == AA_NAV_OK &&
                                      !notification.has_maneuver && !notification.has_road_name);
    check("notification null output",
          aa_nav_decode_notification(NULL, 0u, NULL) == AA_NAV_ERR_ARGUMENT);
}

static void test_names(void)
{
    check("maneuver right", strcmp(aa_nav_maneuver_name(8u), "turn_normal_right") == 0);
    check("maneuver straight", strcmp(aa_nav_maneuver_name(36u), "straight") == 0);
    check("maneuver destination", strcmp(aa_nav_maneuver_name(39u), "destination") == 0);
    check("maneuver roundabout grouped", strcmp(aa_nav_maneuver_name(43u), "roundabout") == 0);
    check("maneuver gap", strcmp(aa_nav_maneuver_name(30u), "unknown") == 0);
    check("maneuver out of range", strcmp(aa_nav_maneuver_name(999u), "unknown") == 0);
    check("side right is the measured one", strcmp(aa_nav_side_name(2u), "right") == 0);
    check("side left", strcmp(aa_nav_side_name(1u), "left") == 0);
    check("side default is unknown", strcmp(aa_nav_side_name(0u), "unknown") == 0);
    check("unit km", strcmp(aa_nav_unit_name(2u), "km") == 0);
    check("unit miles", strcmp(aa_nav_unit_name(5u), "mi_p1") == 0);
    check("state active", strcmp(aa_nav_state_name(1u), "active") == 0);
    check("state rerouting", strcmp(aa_nav_state_name(3u), "rerouting") == 0);
    check("status name", strcmp(aa_nav_status_name(AA_NAV_ERR_FIELD), "field") == 0);
}

int main(void)
{
    test_turn_event();
    test_state();
    test_legacy_turn();
    test_distance_event();
    test_notification();
    test_names();

    if (g_failures != 0) {
        fprintf(stderr, "aa_nav: %d check(s) failed\n", g_failures);
        return 1;
    }

    printf("aa_nav: all checks passed\n");
    return 0;
}
