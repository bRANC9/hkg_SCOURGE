/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Pure encoders for the measured Gen5W MICOM cluster messages.
 *
 * This module only makes byte arrays. It does not call D-Bus, CANService,
 * SetCANMicomRecv or SetCANTPMicomRecv, and it has no transport or I/O. The
 * caller must keep actual cluster writes behind the stationary-car validation
 * gate. The common frame envelope is [CAN id hi][CAN id lo][DLC=8][8 data].
 *
 * Pinned evidence is in docs/22-aa-core.md §5h and comes from the MurzzZ Gen5W
 * research on the matching AppProjection build. Only the maneuver rows listed
 * there are encoded; unsupported maneuvers fail closed rather than map to a
 * nearby arrow. TP text output is an application payload for the 0x049B
 * transport method, not a segmented TP frame: segmentation/sequence numbers are
 * deliberately outside this codec because the evidence does not specify them.
 */
#ifndef AA_CLUSTER_H
#define AA_CLUSTER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_CLUSTER_CAN_FRAME_LEN 11u
#define AA_CLUSTER_TEXT_MAX_UTF8 252u
#define AA_CLUSTER_TP_MAX_BYTES (2u + AA_CLUSTER_TEXT_MAX_UTF8 * 2u)
#define AA_CLUSTER_NEAR_FAR_METERS 400u
#define AA_CLUSTER_TURN_KM_THRESHOLD_METERS 900u
#define AA_CLUSTER_DEST_KM_THRESHOLD_METERS 1000u

#define AA_CLUSTER_ID_TURN 0x0115u
#define AA_CLUSTER_ID_BAR 0x0123u
#define AA_CLUSTER_ID_DESTINATION 0x01E7u
#define AA_CLUSTER_ID_TEXT 0x049Bu

typedef enum {
    AA_CLUSTER_TEXT_STREET = 0,
    AA_CLUSTER_TEXT_DESTINATION = 1
} aa_cluster_text_kind;

typedef enum {
    AA_CLUSTER_OK = 0,
    AA_CLUSTER_ERR_ARGUMENT = -1,
    AA_CLUSTER_ERR_BUFFER = -2,
    AA_CLUSTER_ERR_UNSUPPORTED = -3,
    AA_CLUSTER_ERR_RANGE = -4,
    AA_CLUSTER_ERR_TEXT = -5,
    AA_CLUSTER_ERR_ETA = -6
} aa_cluster_status;

typedef struct {
    uint16_t message_id;
    uint8_t data[AA_CLUSTER_TP_MAX_BYTES];
    size_t len;
} aa_cluster_tp_payload;

/* Encode one 0x115 turn frame from the Android Auto ManeuverType value and
 * distance in metres. Supported enum values are the measured table in §5h. */
aa_cluster_status aa_cluster_encode_turn(uint32_t maneuver, int64_t distance_meters,
                                         uint8_t *out, size_t out_cap, size_t *out_len);

/* Clear only the owned turn arrow (type 08, byte 7 = F0). */
aa_cluster_status aa_cluster_encode_turn_clear(uint8_t *out, size_t out_cap, size_t *out_len);

/* Encode the 0x123 approach bar. At/above 400 m the bar is disabled; below
 * that it is ceil(100*m/400), minimum 1. */
aa_cluster_status aa_cluster_encode_bar(int64_t distance_meters, uint8_t *out, size_t out_cap,
                                        size_t *out_len);

/* Encode 0x1E7. ETA must be a validated local HH:mm string; missing ETA is an
 * error and is never fabricated. */
aa_cluster_status aa_cluster_encode_destination(int64_t distance_meters, const char *eta_hhmm,
                                                uint8_t *out, size_t out_cap, size_t *out_len);

/* UTF-8 text -> TP application payload for message ID 0x049B. Street prefix is
 * F0; destination prefix is F4 00; remaining text is UTF-16LE without an
 * invented terminator. The transport layer still owns TP segmentation. */
aa_cluster_status aa_cluster_encode_text(aa_cluster_text_kind kind, const char *utf8,
                                        aa_cluster_tp_payload *out);

const char *aa_cluster_status_name(aa_cluster_status status);

#ifdef __cplusplus
}
#endif
#endif /* AA_CLUSTER_H */
