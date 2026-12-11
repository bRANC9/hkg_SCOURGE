/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Bounded view of the private VBTSppReceivedDataCfm event used by the
 * experimental CarPlay SPP hook. These offsets are C3-derived and NOT yet
 * verified against the IONIQ 5 vbtd-51 ABI. This decoder performs no I/O and
 * may only be called with a live event pointer supplied by that callback.
 */
#ifndef AA_SPP_RX_EVENT_H
#define AA_SPP_RX_EVENT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_SPP_RX_EVENT_MIN_SIZE 0x5Cu
#define AA_SPP_RX_PEER_LEN 17u
#define AA_SPP_RX_PEER_TEXT_CAP (AA_SPP_RX_PEER_LEN + 1u)
#define AA_SPP_RX_UUID_TEXT_LEN 36u
#define AA_SPP_RX_MAX_PAYLOAD 16384u

#define AA_SPP_RX_EVENT_OFF_PEER_PTR 0x08u
#define AA_SPP_RX_EVENT_OFF_PEER_LEN 0x10u
#define AA_SPP_RX_EVENT_OFF_UUID_PTR 0x30u
#define AA_SPP_RX_EVENT_OFF_UUID_LEN 0x38u
#define AA_SPP_RX_EVENT_OFF_PAYLOAD_PTR 0x50u
#define AA_SPP_RX_EVENT_OFF_PAYLOAD_LEN 0x58u

typedef enum {
    AA_SPP_RX_UUID_HFP_AG = 1,
    AA_SPP_RX_UUID_ANDROID_AUTO = 2
} aa_spp_rx_uuid_kind;

typedef enum {
    AA_SPP_RX_EVENT_OK = 0,
    AA_SPP_RX_EVENT_IGNORED = 1,
    AA_SPP_RX_EVENT_ERR_ARGUMENT = -1,
    AA_SPP_RX_EVENT_ERR_SIZE = -2,
    AA_SPP_RX_EVENT_ERR_PEER = -3,
    AA_SPP_RX_EVENT_ERR_PAYLOAD = -4
} aa_spp_rx_event_status;

typedef struct {
    char peer[AA_SPP_RX_PEER_TEXT_CAP];
    aa_spp_rx_uuid_kind uuid_kind;
    const uint8_t *payload; /* borrowed from the callback event */
    size_t payload_len;
} aa_spp_rx_event;

/* Decode the C3-derived event layout. Pointer fields are copied with memcpy to
 * avoid alignment assumptions; pointed-to strings/data remain callback-owned.
 * Unknown UUIDs return IGNORED. This does not validate vbtd-51 field offsets. */
aa_spp_rx_event_status aa_spp_rx_event_decode(const void *event, size_t event_size,
                                               aa_spp_rx_event *decoded);

#ifdef __cplusplus
}
#endif
#endif /* AA_SPP_RX_EVENT_H */
