/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * SDP: the service record that makes a phone find us, and the two request kinds
 * a phone sends before it opens RFCOMM.
 *
 * Standalone SDP record/responder for the experimental local RFCOMM server
 * advertising UUID 4de17a00-52cb-11e6-bdf4-0800200c9a66.
 * The target vehicle also has a vendor-owned D-Bus ListenSPP method that
 * publishes the Android Auto UUID record and chooses its own RFCOMM channel;
 * an external on-car report observed that channel as 3 (not the test fixture's
 * channel 8). Do not register a duplicate local record on top of vendor vbtd.
 *
 * Data element encoding, pinned from the SDP specification and cross-checked
 * against real records:
 *
 *   header octet = (type << 3) | size_index
 *   type        0 nil, 1 uint, 2 int, 3 UUID, 4 text, 5 bool, 6 sequence,
 *               7 alternative, 8 URL
 *   size index  0..4: 1, 2, 4, 8, 16 octets follow the header
 *               5: one length octet, 6: two, 7: four
 *   so 0x09 00 00 = uint16 attribute id, 0x0A 00 01 00 00 = uint32 handle,
 *   0x19 01 00 = UUID16 0x0100 (L2CAP), 0x1C + 16 octets = UUID128, and
 *   0x35 <len> = sequence shorter than 256 octets.
 *
 * PDU framing: [id u8][transaction u16][parameter length u16][parameters].
 * Implemented request kinds: ServiceSearchRequest (0x02),
 * ServiceAttributeRequest (0x04) and ServiceSearchAttributeRequest (0x06), the
 * last one being what a phone actually uses to resolve the AA UUID.  Everything
 * else is answered with an ErrorResponse instead of being dropped.
 *
 * Named doubt: the search-attribute response nests the attribute list one
 * sequence deeper than the single-attribute response (attributeLists is a
 * sequence of attribute lists).  This code writes that outer sequence; a capture
 * of a real head unit would confirm the nesting in one line.
 *
 * Record contents, in the order BlueZ emits them:
 *   0x0000 ServiceRecordHandle         uint32
 *   0x0001 ServiceClassIDList          sequence of UUID128 (the AA UUID)
 *   0x0004 ProtocolDescriptorList      [L2CAP psm 3][RFCOMM channel]
 *   0x0005 BrowseGroupList             sequence of UUID16 0x1002
 *   0x0006 LanguageBaseAttributeIDList 0x656e, 0x006a, 0x0100
 *   0x0009 BluetoothProfileDescriptorList  UUID128 + version 0x0100
 *   0x0100 ServiceName                 "Android Auto"
 *
 * Nothing here allocates or performs I/O.
 */

#ifndef AA_SDP_H
#define AA_SDP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_SDP_UUID_AA_LEN 16u
#define AA_SDP_MAX_RECORD 256u
#define AA_SDP_MAX_PDU 1024u
#define AA_SDP_L2CAP_PSM_RFCOMM 3u
#define AA_SDP_UUID_PUBLIC_BROWSE_ROOT 0x1002u
#define AA_SDP_UUID_HFP_AG 0x111fu
#define AA_SDP_UUID_HFP_PROFILE 0x111eu
#define AA_SDP_HFP_VERSION_1_8 0x0108u
#define AA_SDP_HANDLE_DEFAULT 0x00010000u

#define AA_SDP_PDU_ERROR_RESPONSE 0x01u
#define AA_SDP_PDU_SERVICE_SEARCH_REQUEST 0x02u
#define AA_SDP_PDU_SERVICE_SEARCH_RESPONSE 0x03u
#define AA_SDP_PDU_SERVICE_ATTRIBUTE_REQUEST 0x04u
#define AA_SDP_PDU_SERVICE_ATTRIBUTE_RESPONSE 0x05u
#define AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_REQUEST 0x06u
#define AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_RESPONSE 0x07u

#define AA_SDP_ERROR_INVALID_SYNTAX 0x0003u
#define AA_SDP_ERROR_INVALID_HANDLE 0x0002u
#define AA_SDP_ERROR_INVALID_CONTINUATION 0x0005u

/* Attribute ids the record uses. */
#define AA_SDP_ATTR_SERVICE_RECORD_HANDLE 0x0000u
#define AA_SDP_ATTR_SERVICE_CLASS_ID_LIST 0x0001u
#define AA_SDP_ATTR_PROTOCOL_DESCRIPTOR_LIST 0x0004u
#define AA_SDP_ATTR_BROWSE_GROUP_LIST 0x0005u
#define AA_SDP_ATTR_LANGUAGE_BASE 0x0006u
#define AA_SDP_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST 0x0009u
#define AA_SDP_ATTR_SERVICE_NAME 0x0100u

typedef enum {
    AA_SDP_OK = 0,
    AA_SDP_ERR_ARGUMENT = -1,
    AA_SDP_ERR_LENGTH = -2,
    AA_SDP_ERR_BUFFER = -3,
    AA_SDP_ERR_SYNTAX = -4,
    AA_SDP_ERR_UNSUPPORTED = -5
} aa_sdp_status;

typedef struct {
    uint32_t handle;
    uint8_t channel;
} aa_sdp_record;

typedef struct {
    uint8_t id;
    uint16_t transaction;
    const uint8_t *params;
    size_t params_len;
} aa_sdp_pdu;

/* The Android Auto wireless service UUID as it goes on the wire. */
void aa_sdp_uuid_aa(uint8_t out[AA_SDP_UUID_AA_LEN]);

aa_sdp_status aa_sdp_parse_pdu(const uint8_t *buf, size_t len, aa_sdp_pdu *pdu);

/* The attribute list of the record: the sequence itself, ready to be placed in
 * a response.  The UUID inside is fixed, the channel and handle are ours. */
aa_sdp_status aa_sdp_build_aa_record(const aa_sdp_record *record, uint8_t *out, size_t cap,
                                     size_t *out_len);

/* HFP Audio Gateway record for a dynamic RFCOMM channel. The service class is
 * UUID 0x111F; the BluetoothProfileDescriptorList identifies Hands-Free
 * 0x111E, version 1.8. Host codec only: no vendor registration or I/O. */
aa_sdp_status aa_sdp_build_hfp_ag_record(const aa_sdp_record *record, uint8_t *out, size_t cap,
                                         size_t *out_len);

/* Answer whatever the phone asked.  Unsupported or malformed requests become an
 * ErrorResponse.  A search for another UUID gets an empty attribute list, which
 * is a valid answer, not an error. */
aa_sdp_status aa_sdp_respond(const uint8_t *request, size_t len, const aa_sdp_record *record,
                             uint8_t *out, size_t cap, size_t *out_len);

const char *aa_sdp_status_name(aa_sdp_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_SDP_H */
