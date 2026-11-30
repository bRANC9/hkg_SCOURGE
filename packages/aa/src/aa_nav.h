/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * NAVIGATION channel (AA5): the turn-by-turn the phone sends, decoded.
 *
 * This is the half of the HUD/cluster work that can be done without a car in
 * front of us: the phone owns navigation, we only receive.  The head unit sends
 * two empty signals to ask for cluster delivery (InstrumentClusterStart/Stop)
 * and otherwise listens.
 *
 * Facts pinned from the open-android-auto navigation channel reference
 * (docs/channels/nav.md, tier notes included there, read 2026-11-25) and from
 * the message IDs observed on the wire:
 *
 *   0x8001 InstrumentClusterStart   HU -> phone   empty
 *   0x8002 InstrumentClusterStop    HU -> phone   empty
 *   0x8003 NavigationState          phone -> HU   state = 1 (0 unavailable,
 *                                                 1 active, 2 inactive,
 *                                                 3 rerouting)
 *   0x8004 NavigationTurnEvent      phone -> HU   flat, ~1 Hz, the minimum
 *                                                 viable HUD source:
 *        road_name = 1 LEN, maneuver_type = 2 VARINT, turn_direction = 3
 *        VARINT, turn_icon = 4 LEN (legacy image bytes), distance_meters = 5
 *        VARINT, distance_unit = 6 VARINT
 *   0x8005 LegacyNavigationTurnEvent, 0x8006 NavigationNotification and
 *   0x8007 NavigationNextTurnDistanceEvent also exist; the flat 0x8004 event is
 *   what a minimal implementation renders from, and the richer ones are decoded
 *   here only far enough to be counted, not guessed at.
 *
 * Enum values: ManeuverType and TurnSide are marked "unverified" in the
 * reference (they map 1:1 to the Android Maneuver.TYPE_* constants).  The names
 * below therefore cover the values the reference spells out and answer
 * "roundabout"/"ferry"/"unknown" for the groups whose individual numbering is
 * not established here - a wrong icon is better than an invented fact.
 * TurnSide: the reference's worked DHU example pairs `RIGHT` with 2, so 2 is
 * right; 0 is read as unspecified (the protobuf default) and 1 as left.  Only
 * the 2 is measured, and the names say so.
 * DistanceDisplayUnit is: 0 unknown, 1 metres, 2 kilometres, 3 kilometres with
 * one decimal, 4 miles, 5 miles with one decimal, 6 feet, 7 yards.
 *
 * Channel number: the head unit assigns channel IDs in its service discovery
 * response, so this channel is whatever this tree advertises
 * (AA_CHANNEL_NAVIGATION).  The reference calls it channel 11 by convention;
 * the number only has to agree with our own discovery payload.
 *
 * Nothing here allocates, logs, reads configuration or performs I/O.
 */

#ifndef AA_NAV_H
#define AA_NAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_channels.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_NAV_MSG_CLUSTER_START 0x8001u
#define AA_NAV_MSG_CLUSTER_STOP 0x8002u
#define AA_NAV_MSG_STATE 0x8003u
#define AA_NAV_MSG_TURN_EVENT 0x8004u
#define AA_NAV_MSG_LEGACY_TURN_EVENT 0x8005u
#define AA_NAV_MSG_NOTIFICATION 0x8006u
#define AA_NAV_MSG_NEXT_TURN_DISTANCE 0x8007u

#define AA_NAV_MAX_ROAD_NAME 63u
#define AA_NAV_MAX_ETA_TEXT 15u
#define AA_NAV_STATE_UNAVAILABLE 0u
#define AA_NAV_STATE_ACTIVE 1u
#define AA_NAV_STATE_INACTIVE 2u
#define AA_NAV_STATE_REROUTING 3u

typedef enum {
    AA_NAV_OK = 0,
    AA_NAV_ERR_ARGUMENT = -1,
    AA_NAV_ERR_LENGTH = -2,
    AA_NAV_ERR_FIELD = -3,
    AA_NAV_ERR_BUFFER = -4
} aa_nav_status;

/* One turn card's worth of state.  has_* says whether the phone actually sent
 * the field: an absent distance is not a distance of zero. */
typedef struct {
    bool has_road_name;
    char road_name[AA_NAV_MAX_ROAD_NAME + 1u];
    bool has_maneuver;
    uint32_t maneuver;
    bool has_side;
    uint32_t side;
    bool has_distance;
    int64_t distance_meters;
    bool has_unit;
    uint32_t unit;
    bool has_icon;
    size_t icon_len;
} aa_nav_turn;

/* 0x8005 LegacyNavigationTurnEvent: the flat legacy pair.  The optional time is
 * the field that burned the reference implementation - the phone may send int64
 * -1 for it, and dropping the whole message took a valid distance with it.  Here
 * -1 means "absent" and the distance survives. */
typedef struct {
    bool has_distance;
    int64_t distance_meters;
    bool has_time;
    int64_t time_seconds;
    bool time_absent_sentinel;
} aa_nav_legacy_turn;

/* 0x8007 NavigationNextTurnDistanceEvent: step distance, then the destination
 * list, the last item being the final destination. */
typedef struct {
    bool has_step_distance;
    int64_t step_distance_meters;
    bool has_destination_distance;
    int64_t destination_distance_meters;
    bool has_eta_text;
    char eta_text[AA_NAV_MAX_ETA_TEXT + 1u];
    bool has_remaining_seconds;
    int64_t remaining_seconds;
} aa_nav_distance_event;

typedef struct {
    bool has_state;
    uint32_t state;
} aa_nav_state;

/* Partial 0x8006 NavigationNotification extraction for a minimal turn card.
 * Only source-backed fields are exposed: first-step maneuver, instruction/road
 * fallback and first destination name. Lanes, icons and ETA are deliberately
 * omitted until their field paths are pinned by a matching capture. */
typedef struct {
    bool has_maneuver;
    uint32_t maneuver;
    bool has_road_name;
    char road_name[AA_NAV_MAX_ROAD_NAME + 1u];
    bool has_destination_name;
    char destination_name[AA_NAV_MAX_ROAD_NAME + 1u];
} aa_nav_notification;

aa_nav_status aa_nav_decode_turn_event(const uint8_t *body, size_t body_len, aa_nav_turn *turn);
aa_nav_status aa_nav_decode_state(const uint8_t *body, size_t body_len, aa_nav_state *state);
aa_nav_status aa_nav_decode_notification(const uint8_t *body, size_t body_len,
                                         aa_nav_notification *notification);
aa_nav_status aa_nav_decode_legacy_turn(const uint8_t *body, size_t body_len,
                                        aa_nav_legacy_turn *legacy);
aa_nav_status aa_nav_decode_distance_event(const uint8_t *body, size_t body_len,
                                           aa_nav_distance_event *event);

/* The encoders exist for the tests and for a head-unit emulator: the phone is
 * the sender of both messages in a real session. */
aa_nav_status aa_nav_encode_turn_event(const aa_nav_turn *turn, uint8_t *out, size_t out_cap,
                                       size_t *out_len);
aa_nav_status aa_nav_encode_state(const aa_nav_state *state, uint8_t *out, size_t out_cap,
                                  size_t *out_len);

const char *aa_nav_maneuver_name(uint32_t value);
const char *aa_nav_side_name(uint32_t value);
const char *aa_nav_unit_name(uint32_t value);
const char *aa_nav_state_name(uint32_t value);
const char *aa_nav_status_name(aa_nav_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_NAV_H */
