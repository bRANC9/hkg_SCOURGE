/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * NAVIGATION channel decoder.  See aa_nav.h for the field facts and for what is
 * knowingly left as "unknown" in the enum names.
 */

#include "aa_nav.h"

#include <string.h>

#include "aa_proto.h"

aa_nav_status aa_nav_decode_turn_event(const uint8_t *body, size_t body_len, aa_nav_turn *turn)
{
    aa_proto_iter iter;

    if (turn == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_NAV_ERR_ARGUMENT;

    memset(turn, 0, sizeof *turn);
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;

        switch (field) {
        case 1u:
            if (wire != AA_PROTO_WIRE_LEN)
                return AA_NAV_ERR_FIELD;
            size_t name_len = 0u;

            if (aa_proto_read_string(&iter, turn->road_name, sizeof turn->road_name, &name_len) !=
                AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            turn->has_road_name = true;
            continue;
        case 2u:
        case 3u:
        case 5u:
        case 6u: {
            uint64_t value = 0u;

            if (wire != AA_PROTO_WIRE_VARINT)
                return AA_NAV_ERR_FIELD;
            if (aa_proto_read_varint(&iter, &value) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            if (field == 2u) {
                turn->maneuver = value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)value;
                turn->has_maneuver = true;
            } else if (field == 3u) {
                turn->side = value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)value;
                turn->has_side = true;
            } else if (field == 5u) {
                turn->distance_meters = (int64_t)value;
                turn->has_distance = true;
            } else {
                turn->unit = value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)value;
                turn->has_unit = true;
            }
            continue;
        }
        case 4u: {
            const uint8_t *data = NULL;
            size_t len = 0u;

            if (wire != AA_PROTO_WIRE_LEN)
                return AA_NAV_ERR_FIELD;
            if (aa_proto_read_len(&iter, &data, &len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            turn->has_icon = true;
            turn->icon_len = len;
            continue;
        }
        default:
            if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            continue;
        }
    }

    return AA_NAV_OK;
}

aa_nav_status aa_nav_decode_state(const uint8_t *body, size_t body_len, aa_nav_state *state)
{
    aa_proto_iter iter;

    if (state == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_NAV_ERR_ARGUMENT;

    memset(state, 0, sizeof *state);
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;

        if (field == 1u) {
            uint64_t value = 0u;

            if (wire != AA_PROTO_WIRE_VARINT)
                return AA_NAV_ERR_FIELD;
            if (aa_proto_read_varint(&iter, &value) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            state->state = value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)value;
            state->has_state = true;
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }

    return AA_NAV_OK;
}

/* 0x8005: field 1 meters to the step, field 2 the optional time.  -1 in field 2
 * is the phone's way of saying "no estimate"; the distance beside it is still
 * good, so the message is never dropped for it. */
aa_nav_status aa_nav_decode_legacy_turn(const uint8_t *body, size_t body_len,
                                        aa_nav_legacy_turn *legacy)
{
    aa_proto_iter iter;

    if (legacy == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_NAV_ERR_ARGUMENT;

    memset(legacy, 0, sizeof *legacy);
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;

        if ((field == 1u || field == 2u) && wire == AA_PROTO_WIRE_VARINT) {
            uint64_t value = 0u;

            if (aa_proto_read_varint(&iter, &value) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            if (field == 1u) {
                if (value > (uint64_t)INT64_MAX)
                    return AA_NAV_ERR_FIELD;
                legacy->distance_meters = (int64_t)value;
                legacy->has_distance = true;
            } else if (value > (uint64_t)INT64_MAX) {
                /* -1 (or any negative) means "no estimate", not a value. */
                legacy->time_absent_sentinel = true;
            } else {
                legacy->time_seconds = (int64_t)value;
                legacy->has_time = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }

    return AA_NAV_OK;
}

/* Read one destination item: 1 -> 1 meters, 2 the local HH:mm text, 3 remaining
 * seconds. */
static aa_nav_status read_destination(const uint8_t *item, size_t item_len, aa_nav_distance_event *event)
{
    aa_proto_iter iter;

    aa_proto_iter_init(&iter, item, item_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;

        if (field == 1u && wire == AA_PROTO_WIRE_LEN) {
            const uint8_t *nested = NULL;
            size_t nested_len = 0u;
            aa_proto_iter inner;

            if (aa_proto_read_len(&iter, &nested, &nested_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            aa_proto_iter_init(&inner, nested, nested_len);
            for (;;) {
                uint32_t inner_field = 0u;
                uint8_t inner_wire = 0u;
                const aa_proto_status inner_status =
                    aa_proto_next(&inner, &inner_field, &inner_wire);

                if (inner_status == AA_PROTO_END)
                    break;
                if (inner_status != AA_PROTO_OK)
                    return AA_NAV_ERR_FIELD;
                if (inner_field == 1u && inner_wire == AA_PROTO_WIRE_VARINT) {
                    uint64_t value = 0u;

                    if (aa_proto_read_varint(&inner, &value) != AA_PROTO_OK)
                        return AA_NAV_ERR_FIELD;
                    if (value > (uint64_t)INT64_MAX)
                        return AA_NAV_ERR_FIELD;
                    event->destination_distance_meters = (int64_t)value;
                    event->has_destination_distance = true;
                    continue;
                }
                if (aa_proto_skip(&inner, inner_wire) != AA_PROTO_OK)
                    return AA_NAV_ERR_FIELD;
            }
            continue;
        }
        if (field == 2u && wire == AA_PROTO_WIRE_LEN) {
            size_t text_len = 0u;

            if (aa_proto_read_string(&iter, event->eta_text, sizeof event->eta_text, &text_len) !=
                AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            event->has_eta_text = true;
            continue;
        }
        if (field == 3u && wire == AA_PROTO_WIRE_VARINT) {
            uint64_t value = 0u;

            if (aa_proto_read_varint(&iter, &value) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            if (value <= (uint64_t)INT64_MAX) {
                event->remaining_seconds = (int64_t)value;
                event->has_remaining_seconds = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }

    return AA_NAV_OK;
}

/* 0x8007: field 1 the step distance, field 2 the destination list (repeated; the
 * last one is the final destination), field 3 the current road. */
aa_nav_status aa_nav_decode_distance_event(const uint8_t *body, size_t body_len,
                                           aa_nav_distance_event *event)
{
    aa_proto_iter iter;

    if (event == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_NAV_ERR_ARGUMENT;

    memset(event, 0, sizeof *event);
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;

        if (field == 1u && wire == AA_PROTO_WIRE_LEN) {
            const uint8_t *nested = NULL;
            size_t nested_len = 0u;
            aa_proto_iter inner;

            if (aa_proto_read_len(&iter, &nested, &nested_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            aa_proto_iter_init(&inner, nested, nested_len);
            for (;;) {
                uint32_t inner_field = 0u;
                uint8_t inner_wire = 0u;
                const aa_proto_status inner_status =
                    aa_proto_next(&inner, &inner_field, &inner_wire);

                if (inner_status == AA_PROTO_END)
                    break;
                if (inner_status != AA_PROTO_OK)
                    return AA_NAV_ERR_FIELD;
                if (inner_field == 1u && inner_wire == AA_PROTO_WIRE_VARINT) {
                    uint64_t value = 0u;

                    if (aa_proto_read_varint(&inner, &value) != AA_PROTO_OK)
                        return AA_NAV_ERR_FIELD;
                    if (value > (uint64_t)INT64_MAX)
                        return AA_NAV_ERR_FIELD;
                    event->step_distance_meters = (int64_t)value;
                    event->has_step_distance = true;
                    continue;
                }
                if (aa_proto_skip(&inner, inner_wire) != AA_PROTO_OK)
                    return AA_NAV_ERR_FIELD;
            }
            continue;
        }
        if (field == 2u && wire == AA_PROTO_WIRE_LEN) {
            const uint8_t *item = NULL;
            size_t item_len = 0u;
            aa_nav_distance_event one;
            aa_nav_status item_status;

            if (aa_proto_read_len(&iter, &item, &item_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            /* Each item overwrites: the last one is the final destination. */
            memset(&one, 0, sizeof one);
            item_status = read_destination(item, item_len, &one);
            if (item_status != AA_NAV_OK)
                return item_status;
            if (one.has_destination_distance) {
                event->destination_distance_meters = one.destination_distance_meters;
                event->has_destination_distance = true;
            }
            if (one.has_eta_text) {
                memcpy(event->eta_text, one.eta_text, sizeof event->eta_text);
                event->has_eta_text = true;
            }
            if (one.has_remaining_seconds) {
                event->remaining_seconds = one.remaining_seconds;
                event->has_remaining_seconds = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }

    return AA_NAV_OK;
}

/* Read the NavigationText-like wrapper used by the pinned 0x8006 paths: its
 * field 1 is UTF-8 text. Unknown fields are skipped. */
static aa_nav_status decode_text_wrapper(const uint8_t *body, size_t body_len, char *out,
                                         size_t out_cap, bool *present)
{
    aa_proto_iter iter;

    if (body == NULL || out == NULL || out_cap == 0u || present == NULL)
        return AA_NAV_ERR_ARGUMENT;
    out[0] = '\0';
    *present = false;
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            return AA_NAV_OK;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
        if (field == 1u) {
            size_t text_len = 0u;

            if (wire != AA_PROTO_WIRE_LEN ||
                aa_proto_read_string(&iter, out, out_cap, &text_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            *present = true;
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }
}

static aa_nav_status decode_maneuver_wrapper(const uint8_t *body, size_t body_len,
                                             uint32_t *maneuver, bool *present)
{
    aa_proto_iter iter;

    if (body == NULL || maneuver == NULL || present == NULL)
        return AA_NAV_ERR_ARGUMENT;
    *maneuver = 0u;
    *present = false;
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            return AA_NAV_OK;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
        if (field == 1u) {
            uint64_t value = 0u;

            if (wire != AA_PROTO_WIRE_VARINT || aa_proto_read_varint(&iter, &value) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            *maneuver = value > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)value;
            *present = true;
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }
}

static aa_nav_status decode_notification_step(const uint8_t *body, size_t body_len,
                                              aa_nav_notification *notification)
{
    aa_proto_iter iter;
    char primary[AA_NAV_MAX_ROAD_NAME + 1u] = {0};
    char fallback[AA_NAV_MAX_ROAD_NAME + 1u] = {0};
    bool has_primary = false;
    bool has_fallback = false;

    aa_proto_iter_init(&iter, body, body_len);
    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            break;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
        if (field == 1u || field == 2u || field == 4u) {
            const uint8_t *nested = NULL;
            size_t nested_len = 0u;
            aa_nav_status nested_status;

            if (wire != AA_PROTO_WIRE_LEN ||
                aa_proto_read_len(&iter, &nested, &nested_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            if (field == 1u) {
                bool present = false;
                uint32_t maneuver = 0u;

                nested_status = decode_maneuver_wrapper(nested, nested_len, &maneuver, &present);
                if (nested_status != AA_NAV_OK)
                    return nested_status;
                if (present && !notification->has_maneuver) {
                    notification->maneuver = maneuver;
                    notification->has_maneuver = true;
                }
            } else if (field == 2u) {
                nested_status = decode_text_wrapper(nested, nested_len, primary, sizeof primary,
                                                    &has_primary);
                if (nested_status != AA_NAV_OK)
                    return nested_status;
            } else {
                nested_status = decode_text_wrapper(nested, nested_len, fallback, sizeof fallback,
                                                    &has_fallback);
                if (nested_status != AA_NAV_OK)
                    return nested_status;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }

    if (has_primary) {
        memcpy(notification->road_name, primary, sizeof primary);
        notification->has_road_name = true;
    } else if (has_fallback) {
        memcpy(notification->road_name, fallback, sizeof fallback);
        notification->has_road_name = true;
    }
    return AA_NAV_OK;
}

aa_nav_status aa_nav_decode_notification(const uint8_t *body, size_t body_len,
                                         aa_nav_notification *notification)
{
    aa_proto_iter iter;
    bool first_step_seen = false;
    bool first_destination_seen = false;

    if (notification == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_NAV_ERR_ARGUMENT;

    memset(notification, 0, sizeof *notification);
    aa_proto_iter_init(&iter, body, body_len);

    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status status = aa_proto_next(&iter, &field, &wire);

        if (status == AA_PROTO_END)
            return AA_NAV_OK;
        if (status != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
        if (field == 1u || field == 2u) {
            const uint8_t *nested = NULL;
            size_t nested_len = 0u;

            if (wire != AA_PROTO_WIRE_LEN ||
                aa_proto_read_len(&iter, &nested, &nested_len) != AA_PROTO_OK)
                return AA_NAV_ERR_FIELD;
            if (field == 1u && !first_step_seen) {
                const aa_nav_status step_status =
                    decode_notification_step(nested, nested_len, notification);

                if (step_status != AA_NAV_OK)
                    return step_status;
                first_step_seen = true;
            } else if (field == 2u && !first_destination_seen) {
                bool present = false;
                const aa_nav_status destination_status =
                    decode_text_wrapper(nested, nested_len, notification->destination_name,
                                        sizeof notification->destination_name, &present);

                if (destination_status != AA_NAV_OK)
                    return destination_status;
                notification->has_destination_name = present;
                first_destination_seen = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_NAV_ERR_FIELD;
    }
}

aa_nav_status aa_nav_encode_turn_event(const aa_nav_turn *turn, uint8_t *out, size_t out_cap,
                                       size_t *out_len)
{
    aa_proto_writer writer;

    if (turn == NULL || out == NULL || out_len == NULL)
        return AA_NAV_ERR_ARGUMENT;
    if (turn->has_road_name && strlen(turn->road_name) > AA_NAV_MAX_ROAD_NAME)
        return AA_NAV_ERR_LENGTH;

    aa_proto_writer_init(&writer, out, out_cap);
    if (turn->has_road_name &&
        aa_proto_put_string_field(&writer, 1u, turn->road_name) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;
    if (turn->has_maneuver &&
        aa_proto_put_varint_field(&writer, 2u, turn->maneuver) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;
    if (turn->has_side && aa_proto_put_varint_field(&writer, 3u, turn->side) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;
    /* Field 4 (the legacy turn image) is decoded but never encoded: it only
     * ever travels phone -> head unit. */
    if (turn->has_distance &&
        aa_proto_put_varint_field(&writer, 5u, (uint64_t)turn->distance_meters) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;
    if (turn->has_unit && aa_proto_put_varint_field(&writer, 6u, turn->unit) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;

    *out_len = aa_proto_writer_len(&writer);
    return AA_NAV_OK;
}

aa_nav_status aa_nav_encode_state(const aa_nav_state *state, uint8_t *out, size_t out_cap,
                                  size_t *out_len)
{
    aa_proto_writer writer;

    if (state == NULL || out == NULL || out_len == NULL)
        return AA_NAV_ERR_ARGUMENT;

    aa_proto_writer_init(&writer, out, out_cap);
    if (state->has_state && aa_proto_put_varint_field(&writer, 1u, state->state) != AA_PROTO_OK)
        return AA_NAV_ERR_BUFFER;

    *out_len = aa_proto_writer_len(&writer);
    return AA_NAV_OK;
}

const char *aa_nav_maneuver_name(uint32_t value)
{
    switch (value) {
    case 0u:
        return "unknown";
    case 1u:
        return "depart";
    case 2u:
        return "name_change";
    case 3u:
        return "keep_left";
    case 4u:
        return "keep_right";
    case 5u:
        return "turn_slight_left";
    case 6u:
        return "turn_slight_right";
    case 7u:
        return "turn_normal_left";
    case 8u:
        return "turn_normal_right";
    case 9u:
        return "turn_sharp_left";
    case 10u:
        return "turn_sharp_right";
    case 11u:
        return "u_turn_left";
    case 12u:
        return "u_turn_right";
    case 13u:
        return "on_ramp_slight_left";
    case 14u:
        return "on_ramp_slight_right";
    case 15u:
        return "on_ramp_normal_left";
    case 16u:
        return "on_ramp_normal_right";
    case 17u:
        return "on_ramp_sharp_left";
    case 18u:
        return "on_ramp_sharp_right";
    case 19u:
        return "on_ramp_u_turn_left";
    case 20u:
        return "on_ramp_u_turn_right";
    case 21u:
        return "off_ramp_slight_left";
    case 22u:
        return "off_ramp_slight_right";
    case 23u:
        return "off_ramp_normal_left";
    case 24u:
        return "off_ramp_normal_right";
    case 25u:
        return "fork_left";
    case 26u:
        return "fork_right";
    case 27u:
        return "merge_left";
    case 28u:
        return "merge_right";
    case 29u:
        return "merge_side_unspecified";
    case 36u:
        return "straight";
    case 39u:
        return "destination";
    case 40u:
        return "destination_straight";
    case 41u:
        return "destination_left";
    case 42u:
        return "destination_right";
    case 32u:
    case 33u:
    case 34u:
    case 35u:
    case 43u:
    case 44u:
    case 45u:
    case 46u:
        return "roundabout";
    case 37u:
    case 38u:
    case 47u:
    case 48u:
    case 49u:
    case 50u:
        return "ferry";
    default:
        return "unknown";
    }
}

const char *aa_nav_side_name(uint32_t value)
{
    /* Only one value is captured: the DHU example in the reference pairs
     * turn_direction RIGHT with 2.  0 is the protobuf default (unspecified) and
     * 1 is left by elimination - both inferred, not measured. */
    switch (value) {
    case 1u:
        return "left";
    case 2u:
        return "right";
    case 0u:
        return "unknown";
    }
    return "unknown";
}

const char *aa_nav_unit_name(uint32_t value)
{
    switch (value) {
    case 0u:
        return "unknown";
    case 1u:
        return "m";
    case 2u:
        return "km";
    case 3u:
        return "km_p1";
    case 4u:
        return "mi";
    case 5u:
        return "mi_p1";
    case 6u:
        return "ft";
    case 7u:
        return "yd";
    }
    return "unknown";
}

const char *aa_nav_state_name(uint32_t value)
{
    switch (value) {
    case AA_NAV_STATE_UNAVAILABLE:
        return "unavailable";
    case AA_NAV_STATE_ACTIVE:
        return "active";
    case AA_NAV_STATE_INACTIVE:
        return "inactive";
    case AA_NAV_STATE_REROUTING:
        return "rerouting";
    }
    return "unknown";
}

const char *aa_nav_status_name(aa_nav_status status)
{
    switch (status) {
    case AA_NAV_OK:
        return "ok";
    case AA_NAV_ERR_ARGUMENT:
        return "argument";
    case AA_NAV_ERR_LENGTH:
        return "length";
    case AA_NAV_ERR_FIELD:
        return "field";
    case AA_NAV_ERR_BUFFER:
        return "buffer";
    }
    return "unknown";
}
