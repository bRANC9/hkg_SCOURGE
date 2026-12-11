/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Wireless Android Auto Bluetooth bootstrap (RFCOMM side).
 *
 * Before any Wi-Fi or TLS exists, the head unit tells the phone which endpoint
 * to dial and which access point to join.  That exchange runs over a Bluetooth
 * RFCOMM socket with its own tiny framing, and it is the first thing an in-car
 * test needs: without it the phone never starts a wireless session.
 *
 * Vendor-target WPP facts, statically recovered with Ghidra from the EU 260128
 * liblinux-head-unit.so and libreceiver-lib.so. These are shipped-code facts,
 * not a capture of a real phone session.
 *
 *   packet  [body length u16 BE][message id u16 BE][protobuf body]
 *           The length excludes the 2-byte message id.
 *   id 1    WifiStartRequest   head unit -> phone   IP field 1, port field 2
 *   id 7    WifiStartResponse  phone -> head unit   MessageStatus field 3
 *   id 2    WifiInfoRequest    phone -> head unit   empty in this flow
 *   id 3    WifiInfoResponse   head unit -> phone   SSID=1, key=2, BSSID=3,
 *                                                   security_mode=4
 *   id 6    WifiConnectStatus  phone -> head unit   MessageStatus field 1
 *
 * The vendor handler treats status 0 as success; ConnectStatus also names status 1
 * as unsolicited and -1..-8 as specific failures. The generated receiver schema
 * has no WifiInfoResponse field 5 and skips it as unknown; the vendor-layout
 * encoder omits it. The field remains only on the explicit shifted compatibility
 * schema. WifiSecurityMode value 8 is accepted by the generated enum validator.
 *
 * The published APK-derived reference uses some different field numbering and
 * status values. Compatibility decoding/pinned field offsets remain available,
 * but the default outgoing schema follows the recovered vendor messages. A static
 * vendor parser still does not prove that the phone uses this exact revision or
 * that an on-car RFCOMM/WPP session works.
 *
 * Local policy: credentials are validated before they are announced (SSID
 * 1..32 bytes, WPA2 key 8..63, BSSID canonical uppercase), an unknown message
 * id is counted and tolerated, and state violations are refused instead of
 * guessed around.
 *
 * Nothing here allocates, logs, reads configuration or performs I/O.
 */

#ifndef AA_BTBOOT_H
#define AA_BTBOOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_BTBOOT_HEADER_LEN 4u
#define AA_BTBOOT_MAX_BODY 256u
#define AA_BTBOOT_MAX_PACKET (AA_BTBOOT_HEADER_LEN + AA_BTBOOT_MAX_BODY)

#define AA_BTBOOT_MSG_START_REQUEST 1u
#define AA_BTBOOT_MSG_INFO_REQUEST 2u
#define AA_BTBOOT_MSG_INFO_RESPONSE 3u
#define AA_BTBOOT_MSG_CONNECT_STATUS 6u
#define AA_BTBOOT_MSG_START_RESPONSE 7u
#define AA_BTBOOT_MSG_VERSION_REQUEST 4u
#define AA_BTBOOT_MSG_VERSION_RESPONSE 5u
#define AA_BTBOOT_MSG_SETUP_INFO 11u

#define AA_BTBOOT_SECURITY_WPA2_PERSONAL 8u
#define AA_BTBOOT_AP_STATIC 0u
#define AA_BTBOOT_AP_DYNAMIC 1u

/* Which protobuf field numbering the session uses (see above). */
#define AA_BTBOOT_FIELDS_GUIDE 0u
#define AA_BTBOOT_FIELDS_APK 1u

/* The APK-derived reference calls SUCCESS 12 where the guide says 0. */
#define AA_BTBOOT_STATUS_SUCCESS_GUIDE 0u
#define AA_BTBOOT_STATUS_SUCCESS_APK 12u

#define AA_BTBOOT_MAX_IP 15u
#define AA_BTBOOT_MAX_SSID 32u
#define AA_BTBOOT_MAX_KEY 63u
#define AA_BTBOOT_MIN_KEY 8u
#define AA_BTBOOT_BSSID_LEN 17u
#define AA_BTBOOT_MAX_CHANNELS 16u
#define AA_BTBOOT_MAX_SETUP_TOKEN 64u
#define AA_BTBOOT_MAX_DEVICE_SERIAL 64u

typedef enum {
    AA_BTBOOT_OK = 0,
    AA_BTBOOT_ERR_ARGUMENT = -1,
    AA_BTBOOT_ERR_STATE = -2,
    AA_BTBOOT_ERR_LENGTH = -3,
    AA_BTBOOT_ERR_BUFFER = -4,
    AA_BTBOOT_ERR_FIELD = -5,
    AA_BTBOOT_ERR_REFUSED = -6
} aa_btboot_status;

typedef enum {
    AA_BTBOOT_IDLE = 0,
    AA_BTBOOT_START_SENT = 1,
    AA_BTBOOT_AWAIT_INFO = 2,
    AA_BTBOOT_INFO_SENT = 3,
    AA_BTBOOT_CONNECTED = 4,
    AA_BTBOOT_FAILED = 5,
    AA_BTBOOT_VERSION_SENT = 6
} aa_btboot_state;

typedef struct {
    char ip[AA_BTBOOT_MAX_IP + 1u];
    uint32_t port;
} aa_btboot_start;

typedef struct {
    char ssid[AA_BTBOOT_MAX_SSID + 1u];
    char key[AA_BTBOOT_MAX_KEY + 1u];
    char bssid[AA_BTBOOT_BSSID_LEN + 1u];
    uint32_t security_mode;
    uint32_t ap_type;
} aa_btboot_info;

typedef struct {
    uint32_t major_version;
    uint32_t minor_version;
    uint32_t wifi_channel_preference;
    uint32_t supported_channels[AA_BTBOOT_MAX_CHANNELS];
    size_t supported_channels_count;
} aa_btboot_version_request;

typedef struct {
    uint32_t major_version;
    uint32_t minor_version;
    uint32_t version_status;
    uint32_t selected_wifi_channel_type;
    bool has_major_version;
    bool has_minor_version;
    bool has_version_status;
    bool has_selected_channel_type;
    char device_serial[AA_BTBOOT_MAX_DEVICE_SERIAL + 1u];
} aa_btboot_version_response;

typedef struct {
    uint32_t major_version;
    uint32_t minor_version;
    uint8_t setup_token[AA_BTBOOT_MAX_SETUP_TOKEN];
    size_t setup_token_len;
    char ip[AA_BTBOOT_MAX_IP + 1u];
    uint32_t port;
    aa_btboot_info access_point;
    uint32_t supported_channels[AA_BTBOOT_MAX_CHANNELS];
    size_t supported_channels_count;
} aa_btboot_setup_info;

typedef struct {
    aa_btboot_state state;
    aa_btboot_start start;
    aa_btboot_info info;
    bool credentials_set;
    bool length_includes_message_id;
    uint8_t field_offset;
    bool field_offset_pinned;
    bool wpp_v41;
    uint32_t ap_channel_mhz;
    bool version_status_known;
    int32_t version_status;
    uint32_t ignored;
    uint32_t errors;
} aa_btboot;

void aa_btboot_reset(aa_btboot *boot);

/* Validate AP credentials before the phone asks for WifiInfoResponse. WPP starts
 * on Bluetooth while the AP may still be coming up, so aa_btboot_begin needs only
 * the fixed endpoint and credentials may be supplied before InfoRequest. */
aa_btboot_status aa_btboot_set_credentials(aa_btboot *boot, const aa_btboot_info *info);

/* Phone-side WPP 16.1+ codecs, kept separate from the vendor-observed legacy state
 * machine. WifiSetupInfo requires an explicit caller-supplied setup token; this
 * API never fabricates one or changes the legacy default profile. */
aa_btboot_status aa_btboot_pack_version_request(const aa_btboot_version_request *request,
                                                bool length_includes_message_id, uint8_t *out,
                                                size_t out_cap, size_t *out_len);
aa_btboot_status aa_btboot_unpack_version_response(const uint8_t *packet, size_t packet_len,
                                                   bool length_includes_message_id,
                                                   aa_btboot_version_response *response,
                                                   size_t *consumed);
aa_btboot_status aa_btboot_pack_setup_info(const aa_btboot_setup_info *setup,
                                           bool length_includes_message_id, uint8_t *out,
                                           size_t out_cap, size_t *out_len);

/* Framing. */
aa_btboot_status aa_btboot_pack(uint16_t message_id, const uint8_t *body, size_t body_len,
                                bool length_includes_message_id, uint8_t *out, size_t out_cap,
                                size_t *out_len);
aa_btboot_status aa_btboot_unpack(const uint8_t *buf, size_t len, bool length_includes_message_id,
                                  uint16_t *message_id, const uint8_t **body, size_t *body_len,
                                  size_t *consumed);

/* Override the vendor-observed body-only length convention for a compatibility
 * peer. The default excludes the message-id word; set before aa_btboot_begin. */
void aa_btboot_set_framing(aa_btboot *boot, bool length_includes_message_id);

/* Pin the compatibility field numbering for StartRequest/InfoResponse: offset 0
 * uses fields from 1, offset 1 shifts them to fields from 2. StartResponse's
 * vendor status field 3 is message-specific and does not change this offset. */
void aa_btboot_set_field_offset(aa_btboot *boot, uint8_t offset);

/* The numbering this session is using, after any adoption from the phone. */
uint8_t aa_btboot_field_offset(const aa_btboot *boot);

/* Emit the start request (stage 1) and move to START_SENT. This does not require
 * AP credentials; they are required before responding to InfoRequest. */
aa_btboot_status aa_btboot_begin(aa_btboot *boot, const aa_btboot_start *start, uint8_t *packet,
                                 size_t packet_cap, size_t *packet_len);

/* Begin the native WPP 4.1 version exchange (ID 4); after ID 5, the state
 * machine emits the endpoint/AP WifiStartRequest (ID 1). ap_channel_mhz is the
 * operating frequency, e.g. 5180. Requires credentials to be set first. */
aa_btboot_status aa_btboot_begin_wpp41(aa_btboot *boot, const aa_btboot_start *start,
                                       uint32_t ap_channel_mhz, uint8_t *packet,
                                       size_t packet_cap, size_t *packet_len);

/* Consume a peer message.  reply_len is 0 when nothing has to be sent, and at
 * most one reply packet is produced (the info response). */
aa_btboot_status aa_btboot_on_packet(aa_btboot *boot, uint16_t message_id, const uint8_t *body,
                                     size_t body_len, uint8_t *reply, size_t reply_cap,
                                     size_t *reply_len);

/* Canonical BSSID text ("DC:A6:32:E7:5A:FE") and its strict parser. */
bool aa_btboot_bssid_text(const uint8_t mac[6], char out[AA_BTBOOT_BSSID_LEN + 1u]);
aa_btboot_status aa_btboot_bssid_parse(const char *text, uint8_t mac[6]);

const char *aa_btboot_state_name(aa_btboot_state state);
const char *aa_btboot_status_name(aa_btboot_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_BTBOOT_H */
