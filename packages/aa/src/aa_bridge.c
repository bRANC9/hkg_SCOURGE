/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only AA feature bridge. Navigation bytes are received from aa_session
 * after TLS decryption; the output queue contains only source-backed cluster
 * frames and MICOM text payloads. A separate, parked-car-gated owner must send
 * those bytes. The Battery path reuses aa_session's request-gated EV model.
 */
#include "aa_bridge.h"

#include <string.h>

static void session_navigation(void *context, uint16_t message_id,
                               const uint8_t *body, size_t body_len);

static aa_bridge_status append_action(aa_bridge_output *actions, size_t *count,
                                      aa_bridge_output_kind kind, uint16_t message_id,
                                      const uint8_t *bytes, size_t len)
{
    aa_bridge_output *action;

    if (actions == NULL || count == NULL || bytes == NULL || *count >= AA_BRIDGE_MAX_MESSAGE_OUTPUTS ||
        len > AA_CLUSTER_TP_MAX_BYTES)
        return AA_BRIDGE_ERR_QUEUE;
    action = &actions[*count];
    memset(action, 0, sizeof *action);
    action->kind = kind;
    action->message_id = message_id;
    memcpy(action->bytes, bytes, len);
    action->len = len;
    (*count)++;
    return AA_BRIDGE_OK;
}

static aa_bridge_status append_can(aa_bridge_output *actions, size_t *count, uint16_t can_id,
                                   const uint8_t *frame, size_t frame_len)
{
    if (frame_len != AA_CLUSTER_CAN_FRAME_LEN)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_action(actions, count, AA_BRIDGE_OUTPUT_CAN_FRAME, can_id, frame, frame_len);
}

static aa_bridge_status append_turn(aa_bridge *bridge, aa_bridge_output *actions, size_t *count,
                                    uint32_t maneuver, int64_t distance_meters)
{
    uint8_t frame[AA_CLUSTER_CAN_FRAME_LEN];
    size_t frame_len = 0u;
    const aa_cluster_status status =
        aa_cluster_encode_turn(maneuver, distance_meters, frame, sizeof frame, &frame_len);

    if (status == AA_CLUSTER_ERR_UNSUPPORTED) {
        bridge->unsupported_maneuvers++;
        return AA_BRIDGE_IGNORED;
    }
    if (status != AA_CLUSTER_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_can(actions, count, AA_CLUSTER_ID_TURN, frame, frame_len);
}

static aa_bridge_status append_bar(aa_bridge_output *actions, size_t *count,
                                   int64_t distance_meters)
{
    uint8_t frame[AA_CLUSTER_CAN_FRAME_LEN];
    size_t frame_len = 0u;

    if (distance_meters < 0)
        return AA_BRIDGE_ERR_CLUSTER;
    if (aa_cluster_encode_bar(distance_meters, frame, sizeof frame, &frame_len) != AA_CLUSTER_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_can(actions, count, AA_CLUSTER_ID_BAR, frame, frame_len);
}

static aa_bridge_status append_turn_clear(aa_bridge_output *actions, size_t *count)
{
    uint8_t frame[AA_CLUSTER_CAN_FRAME_LEN];
    size_t frame_len = 0u;

    if (aa_cluster_encode_turn_clear(frame, sizeof frame, &frame_len) != AA_CLUSTER_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_can(actions, count, AA_CLUSTER_ID_TURN, frame, frame_len);
}

static aa_bridge_status append_text(aa_bridge *bridge, aa_bridge_output *actions, size_t *count,
                                    aa_cluster_text_kind kind, const char *text)
{
    aa_cluster_tp_payload payload;
    const aa_cluster_status status = aa_cluster_encode_text(kind, text, &payload);

    if (status == AA_CLUSTER_ERR_TEXT) {
        bridge->invalid_text++;
        return AA_BRIDGE_IGNORED;
    }
    if (status != AA_CLUSTER_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_action(actions, count, AA_BRIDGE_OUTPUT_TP_PAYLOAD, payload.message_id,
                         payload.data, payload.len);
}

static aa_bridge_status append_destination(aa_bridge *bridge, aa_bridge_output *actions,
                                           size_t *count, const aa_nav_distance_event *event)
{
    uint8_t frame[AA_CLUSTER_CAN_FRAME_LEN];
    size_t frame_len = 0u;
    aa_cluster_status status;

    if (!event->has_destination_distance || !event->has_eta_text)
        return AA_BRIDGE_IGNORED;
    status = aa_cluster_encode_destination(event->destination_distance_meters, event->eta_text,
                                           frame, sizeof frame, &frame_len);
    if (status == AA_CLUSTER_ERR_ETA) {
        bridge->invalid_eta++;
        return AA_BRIDGE_IGNORED;
    }
    if (status != AA_CLUSTER_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return append_can(actions, count, AA_CLUSTER_ID_DESTINATION, frame, frame_len);
}

static aa_bridge_status commit_actions(aa_bridge *bridge, const aa_bridge_output *actions,
                                       size_t count)
{
    size_t i;

    if (count > AA_BRIDGE_OUTPUT_QUEUE_DEPTH - bridge->queue_count) {
        bridge->output_overflows++;
        return AA_BRIDGE_ERR_QUEUE;
    }
    for (i = 0u; i < count; i++) {
        const size_t index = (bridge->queue_head + bridge->queue_count) %
                             AA_BRIDGE_OUTPUT_QUEUE_DEPTH;
        bridge->queue[index] = actions[i];
        bridge->queue_count++;
    }
    return AA_BRIDGE_OK;
}

static bool navigation_active(const aa_bridge *bridge)
{
    return !bridge->nav_state_known || bridge->nav_active;
}

static bool current_maneuver(const aa_bridge *bridge, uint32_t *maneuver)
{
    if (bridge->have_turn && bridge->turn.has_maneuver) {
        *maneuver = bridge->turn.maneuver;
        return true;
    }
    if (bridge->have_notification && bridge->notification.has_maneuver) {
        *maneuver = bridge->notification.maneuver;
        return true;
    }
    return false;
}

static bool current_step_distance(const aa_bridge *bridge, int64_t *distance_meters)
{
    if (bridge->have_distance && bridge->distance.has_step_distance) {
        *distance_meters = bridge->distance.step_distance_meters;
        return true;
    }
    if (bridge->have_turn && bridge->turn.has_distance) {
        *distance_meters = bridge->turn.distance_meters;
        return true;
    }
    return false;
}

static aa_bridge_status handle_state(aa_bridge *bridge, const uint8_t *body, size_t body_len)
{
    aa_nav_state state;
    aa_bridge_output actions[AA_BRIDGE_MAX_MESSAGE_OUTPUTS];
    size_t count = 0u;
    aa_nav_status nav_status = aa_nav_decode_state(body, body_len, &state);

    if (nav_status != AA_NAV_OK) {
        bridge->malformed_messages++;
        return AA_BRIDGE_ERR_NAV;
    }
    if (!state.has_state) {
        bridge->ignored_messages++;
        return AA_BRIDGE_IGNORED;
    }
    if (state.state > AA_NAV_STATE_REROUTING) {
        bridge->ignored_messages++;
        return AA_BRIDGE_IGNORED;
    }

    bridge->nav_state_known = true;
    bridge->nav_active = state.state == AA_NAV_STATE_ACTIVE ||
                         state.state == AA_NAV_STATE_REROUTING;
    if (bridge->nav_active)
        return AA_BRIDGE_OK;

    bridge->have_turn = false;
    bridge->have_distance = false;
    bridge->have_notification = false;
    memset(&bridge->turn, 0, sizeof bridge->turn);
    memset(&bridge->distance, 0, sizeof bridge->distance);
    memset(&bridge->notification, 0, sizeof bridge->notification);
    if (append_turn_clear(actions, &count) != AA_BRIDGE_OK ||
        append_bar(actions, &count, AA_CLUSTER_NEAR_FAR_METERS) != AA_BRIDGE_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return commit_actions(bridge, actions, count);
}

static aa_bridge_status handle_turn(aa_bridge *bridge, const uint8_t *body, size_t body_len)
{
    aa_nav_turn turn;
    aa_bridge_output actions[AA_BRIDGE_MAX_MESSAGE_OUTPUTS];
    size_t count = 0u;
    int64_t distance_meters = 0;
    bool has_distance;
    aa_nav_status nav_status = aa_nav_decode_turn_event(body, body_len, &turn);

    if (nav_status != AA_NAV_OK) {
        bridge->malformed_messages++;
        return AA_BRIDGE_ERR_NAV;
    }
    if (!navigation_active(bridge))
        return AA_BRIDGE_IGNORED;
    bridge->turn = turn;
    bridge->have_turn = true;
    has_distance = current_step_distance(bridge, &distance_meters);
    if (turn.has_distance) {
        distance_meters = turn.distance_meters;
        has_distance = true;
    }
    if (turn.has_maneuver && has_distance) {
        const aa_bridge_status status =
            append_turn(bridge, actions, &count, turn.maneuver, distance_meters);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    if (has_distance) {
        const aa_bridge_status status = append_bar(actions, &count, distance_meters);
        if (status != AA_BRIDGE_OK)
            return status;
    }
    if (turn.has_road_name && turn.road_name[0] != '\0') {
        const aa_bridge_status status =
            append_text(bridge, actions, &count, AA_CLUSTER_TEXT_STREET, turn.road_name);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    return commit_actions(bridge, actions, count);
}

static aa_bridge_status handle_legacy_turn(aa_bridge *bridge, const uint8_t *body,
                                           size_t body_len)
{
    aa_nav_legacy_turn legacy;
    aa_bridge_output actions[AA_BRIDGE_MAX_MESSAGE_OUTPUTS];
    size_t count = 0u;
    uint32_t maneuver = 0u;
    aa_nav_status nav_status = aa_nav_decode_legacy_turn(body, body_len, &legacy);

    if (nav_status != AA_NAV_OK) {
        bridge->malformed_messages++;
        return AA_BRIDGE_ERR_NAV;
    }
    if (!navigation_active(bridge) || !legacy.has_distance)
        return AA_BRIDGE_IGNORED;
    if (!bridge->have_distance)
        memset(&bridge->distance, 0, sizeof bridge->distance);
    bridge->have_distance = true;
    bridge->distance.has_step_distance = true;
    bridge->distance.step_distance_meters = legacy.distance_meters;
    if (current_maneuver(bridge, &maneuver)) {
        const aa_bridge_status status = append_turn(bridge, actions, &count, maneuver,
                                                    legacy.distance_meters);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    if (append_bar(actions, &count, legacy.distance_meters) != AA_BRIDGE_OK)
        return AA_BRIDGE_ERR_CLUSTER;
    return commit_actions(bridge, actions, count);
}

static aa_bridge_status handle_notification(aa_bridge *bridge, const uint8_t *body,
                                            size_t body_len)
{
    aa_nav_notification notification;
    aa_bridge_output actions[AA_BRIDGE_MAX_MESSAGE_OUTPUTS];
    size_t count = 0u;
    uint32_t maneuver = 0u;
    int64_t distance_meters = 0;
    bool has_distance;
    aa_nav_status nav_status = aa_nav_decode_notification(body, body_len, &notification);

    if (nav_status != AA_NAV_OK) {
        bridge->malformed_messages++;
        return AA_BRIDGE_ERR_NAV;
    }
    if (!navigation_active(bridge))
        return AA_BRIDGE_IGNORED;
    bridge->notification = notification;
    bridge->have_notification = true;
    has_distance = current_step_distance(bridge, &distance_meters);
    if (notification.has_maneuver && has_distance) {
        const aa_bridge_status status = append_turn(bridge, actions, &count,
                                                    notification.maneuver, distance_meters);
        if (status < AA_BRIDGE_OK)
            return status;
    } else if (current_maneuver(bridge, &maneuver) && has_distance) {
        const aa_bridge_status status = append_turn(bridge, actions, &count, maneuver,
                                                    distance_meters);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    if (notification.has_road_name && notification.road_name[0] != '\0') {
        const aa_bridge_status status = append_text(bridge, actions, &count,
                                                    AA_CLUSTER_TEXT_STREET,
                                                    notification.road_name);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    if (notification.has_destination_name && notification.destination_name[0] != '\0') {
        const aa_bridge_status status = append_text(bridge, actions, &count,
                                                    AA_CLUSTER_TEXT_DESTINATION,
                                                    notification.destination_name);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    return commit_actions(bridge, actions, count);
}

static aa_bridge_status handle_distance(aa_bridge *bridge, const uint8_t *body, size_t body_len)
{
    aa_nav_distance_event event;
    aa_bridge_output actions[AA_BRIDGE_MAX_MESSAGE_OUTPUTS];
    size_t count = 0u;
    uint32_t maneuver = 0u;
    aa_nav_status nav_status = aa_nav_decode_distance_event(body, body_len, &event);

    if (nav_status != AA_NAV_OK) {
        bridge->malformed_messages++;
        return AA_BRIDGE_ERR_NAV;
    }
    if (!navigation_active(bridge))
        return AA_BRIDGE_IGNORED;
    bridge->distance = event;
    bridge->have_distance = true;
    if (event.has_step_distance) {
        if (current_maneuver(bridge, &maneuver)) {
            const aa_bridge_status status = append_turn(bridge, actions, &count, maneuver,
                                                        event.step_distance_meters);
            if (status < AA_BRIDGE_OK)
                return status;
        }
        if (append_bar(actions, &count, event.step_distance_meters) != AA_BRIDGE_OK)
            return AA_BRIDGE_ERR_CLUSTER;
    }
    if (event.has_destination_distance && event.has_eta_text) {
        const aa_bridge_status status = append_destination(bridge, actions, &count, &event);
        if (status < AA_BRIDGE_OK)
            return status;
    }
    return commit_actions(bridge, actions, count);
}

static void session_navigation(void *context, uint16_t message_id,
                               const uint8_t *body, size_t body_len)
{
    aa_bridge *bridge = context;

    if (bridge != NULL)
        (void)aa_bridge_on_navigation(bridge, message_id, body, body_len);
}

aa_bridge_status aa_bridge_init(aa_bridge *bridge, aa_session *phone_session)
{
    if (bridge == NULL || phone_session == NULL)
        return AA_BRIDGE_ERR_ARGUMENT;
    memset(bridge, 0, sizeof *bridge);
    bridge->phone_session = phone_session;
    aa_session_set_navigation_handler(phone_session, session_navigation, bridge);
    return AA_BRIDGE_OK;
}

void aa_bridge_detach(aa_bridge *bridge)
{
    if (bridge == NULL)
        return;
    if (bridge->phone_session != NULL)
        aa_session_set_navigation_handler(bridge->phone_session, NULL, NULL);
    bridge->phone_session = NULL;
}

aa_bridge_status aa_bridge_update_vehicle(aa_bridge *bridge, const aa_sensor_vehicle *vehicle)
{
    if (bridge == NULL || bridge->phone_session == NULL || vehicle == NULL)
        return AA_BRIDGE_ERR_ARGUMENT;
    return aa_session_set_vehicle(bridge->phone_session, vehicle) == AA_SESSION_OK
               ? AA_BRIDGE_OK
               : AA_BRIDGE_ERR_SESSION;
}

aa_bridge_status aa_bridge_on_navigation(aa_bridge *bridge, uint16_t message_id,
                                         const uint8_t *body, size_t body_len)
{
    if (bridge == NULL || (body == NULL && body_len != 0u))
        return AA_BRIDGE_ERR_ARGUMENT;
    bridge->navigation_messages++;
    switch (message_id) {
    case AA_NAV_MSG_STATE:
        return handle_state(bridge, body, body_len);
    case AA_NAV_MSG_TURN_EVENT:
        return handle_turn(bridge, body, body_len);
    case AA_NAV_MSG_LEGACY_TURN_EVENT:
        return handle_legacy_turn(bridge, body, body_len);
    case AA_NAV_MSG_NOTIFICATION:
        return handle_notification(bridge, body, body_len);
    case AA_NAV_MSG_NEXT_TURN_DISTANCE:
        return handle_distance(bridge, body, body_len);
    case AA_NAV_MSG_CLUSTER_START:
    case AA_NAV_MSG_CLUSTER_STOP:
    default:
        bridge->ignored_messages++;
        return AA_BRIDGE_IGNORED;
    }
}

size_t aa_bridge_pending(const aa_bridge *bridge)
{
    return bridge == NULL ? 0u : bridge->queue_count;
}

bool aa_bridge_peek(const aa_bridge *bridge, aa_bridge_output *out)
{
    if (bridge == NULL || out == NULL || bridge->queue_count == 0u)
        return false;
    *out = bridge->queue[bridge->queue_head];
    return true;
}

void aa_bridge_consume(aa_bridge *bridge)
{
    if (bridge == NULL || bridge->queue_count == 0u)
        return;
    bridge->queue_head = (bridge->queue_head + 1u) % AA_BRIDGE_OUTPUT_QUEUE_DEPTH;
    bridge->queue_count--;
}

const char *aa_bridge_status_name(aa_bridge_status status)
{
    switch (status) {
    case AA_BRIDGE_OK:
        return "ok";
    case AA_BRIDGE_IGNORED:
        return "ignored";
    case AA_BRIDGE_ERR_ARGUMENT:
        return "argument";
    case AA_BRIDGE_ERR_NAV:
        return "navigation";
    case AA_BRIDGE_ERR_CLUSTER:
        return "cluster";
    case AA_BRIDGE_ERR_QUEUE:
        return "queue";
    case AA_BRIDGE_ERR_SESSION:
        return "session";
    }
    return "unknown";
}
