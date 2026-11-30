/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-testable feature seam for the AA pass-through bridge. It observes
 * phone-originated NAVIGATION messages from aa_session, turns only measured
 * fields into queued Gen5W cluster bytes, and pushes Battery-owned vehicle
 * snapshots into the existing AA SENSOR path. It never writes CAN, calls D-Bus,
 * or touches a transport; a future parked-car-gated sender drains the queue.
 */
#ifndef AA_BRIDGE_H
#define AA_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_cluster.h"
#include "aa_nav.h"
#include "aa_sensor.h"
#include "aa_session.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_BRIDGE_OUTPUT_QUEUE_DEPTH 8u
#define AA_BRIDGE_MAX_MESSAGE_OUTPUTS 3u

typedef enum {
    AA_BRIDGE_OK = 0,
    AA_BRIDGE_IGNORED = 1,
    AA_BRIDGE_ERR_ARGUMENT = -1,
    AA_BRIDGE_ERR_NAV = -2,
    AA_BRIDGE_ERR_CLUSTER = -3,
    AA_BRIDGE_ERR_QUEUE = -4,
    AA_BRIDGE_ERR_SESSION = -5
} aa_bridge_status;

typedef enum {
    AA_BRIDGE_OUTPUT_CAN_FRAME = 1,
    AA_BRIDGE_OUTPUT_TP_PAYLOAD = 2
} aa_bridge_output_kind;

typedef struct {
    aa_bridge_output_kind kind;
    /* CAN ID for CAN_FRAME, or MICOM TP message ID for TP_PAYLOAD. */
    uint16_t message_id;
    /* CAN_FRAME stores the complete 11-byte [id-hi,id-lo,dlc,data] envelope.
     * TP_PAYLOAD stores the application payload; MICOM owns segmentation. */
    uint8_t bytes[AA_CLUSTER_TP_MAX_BYTES];
    size_t len;
} aa_bridge_output;

typedef struct {
    aa_session *phone_session;
    bool nav_state_known;
    bool nav_active;
    bool have_turn;
    aa_nav_turn turn;
    bool have_distance;
    aa_nav_distance_event distance;
    bool have_notification;
    aa_nav_notification notification;
    aa_bridge_output queue[AA_BRIDGE_OUTPUT_QUEUE_DEPTH];
    size_t queue_head;
    size_t queue_count;
    uint32_t navigation_messages;
    uint32_t ignored_messages;
    uint32_t malformed_messages;
    uint32_t unsupported_maneuvers;
    uint32_t invalid_eta;
    uint32_t invalid_text;
    uint32_t output_overflows;
} aa_bridge;

/* Attach after aa_session_reset. The bridge registers a synchronous NAVIGATION
 * observer and keeps no pointer to the message body after the callback returns. */
aa_bridge_status aa_bridge_init(aa_bridge *bridge, aa_session *phone_session);
void aa_bridge_detach(aa_bridge *bridge);

/* Push the current Battery-owned vehicle snapshot through the session's existing
 * request-gated SENSOR encoder. Invalid/range-gated values remain silent. */
aa_bridge_status aa_bridge_update_vehicle(aa_bridge *bridge,
                                          const aa_sensor_vehicle *vehicle);

/* Direct form used by host tests and by a future protocol adapter. body excludes
 * the two-byte AA message ID. Unknown/opposite-direction messages are ignored. */
aa_bridge_status aa_bridge_on_navigation(aa_bridge *bridge, uint16_t message_id,
                                         const uint8_t *body, size_t body_len);

size_t aa_bridge_pending(const aa_bridge *bridge);
bool aa_bridge_peek(const aa_bridge *bridge, aa_bridge_output *out);
void aa_bridge_consume(aa_bridge *bridge);
const char *aa_bridge_status_name(aa_bridge_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_BRIDGE_H */
