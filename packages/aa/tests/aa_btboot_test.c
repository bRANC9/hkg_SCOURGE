/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Standalone tests for the wireless Bluetooth bootstrap: the packet framing, the
 * fixed start and info-response vectors, the strict credential validation and
 * the five-stage state machine, including both framing readings.  No Bluetooth
 * stack and no phone are involved.
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_btboot.h"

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
    if ((hex_len % 2u) != 0u || hex_len / 2u > cap)
        return 0u;
    size_t count = 0u;
    for (size_t i = 0u; i < hex_len; i += 2u) {
        int hi = -1;
        int lo = -1;
        const char a = hex[i];
        const char b = hex[i + 1u];
        if (a >= '0' && a <= '9')
            hi = a - '0';
        else if (a >= 'a' && a <= 'f')
            hi = a - 'a' + 10;
        if (b >= '0' && b <= '9')
            lo = b - '0';
        else if (b >= 'a' && b <= 'f')
            lo = b - 'a' + 10;
        if (hi < 0 || lo < 0)
            return 0u;
        out[count++] = (uint8_t)((hi << 4) | lo);
    }
    return count;
}

static bool bytes_are(const uint8_t *data, size_t len, const char *hex)
{
    uint8_t expected[AA_BTBOOT_MAX_PACKET];
    const size_t expected_len = hex_to_bytes(hex, expected, sizeof expected);
    return expected_len == len && memcmp(data, expected, len) == 0;
}

static void default_info(aa_btboot_info *info)
{
    memset(info, 0, sizeof *info);
    strcpy(info->ssid, "SCOURGE-AA");
    strcpy(info->key, "testpass123");
    strcpy(info->bssid, "DC:A6:32:E7:5A:FE");
    info->security_mode = AA_BTBOOT_SECURITY_WPA2_PERSONAL;
    info->ap_type = AA_BTBOOT_AP_DYNAMIC;
}

static void test_bssid(void)
{
    const uint8_t mac[6] = {0xDCu, 0xA6u, 0x32u, 0xE7u, 0x5Au, 0xFEu};
    char text[AA_BTBOOT_BSSID_LEN + 1u];
    check("bssid text", aa_btboot_bssid_text(mac, text));
    check("bssid text value", strcmp(text, "DC:A6:32:E7:5A:FE") == 0);

    uint8_t parsed[6];
    check("bssid parse", aa_btboot_bssid_parse(text, parsed) == AA_BTBOOT_OK);
    check("bssid roundtrip", memcmp(parsed, mac, 6) == 0);

    check("bssid short", aa_btboot_bssid_parse("DC:A6:32", parsed) == AA_BTBOOT_ERR_FIELD);
    check("bssid lowercase", aa_btboot_bssid_parse("dc:a6:32:e7:5a:fe", parsed) == AA_BTBOOT_ERR_FIELD);
    check("bssid separators", aa_btboot_bssid_parse("DC-A6-32-E7-5A-FE", parsed) == AA_BTBOOT_ERR_FIELD);
    check("bssid null", aa_btboot_bssid_parse(NULL, parsed) == AA_BTBOOT_ERR_ARGUMENT);
}

static void test_framing(void)
{
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = hex_to_bytes("0a0931302e302e322e313010a829", body, sizeof body);
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;

    /* Compatibility reading: some references count the message id too. */
    check("pack includes message id", aa_btboot_pack(AA_BTBOOT_MSG_START_REQUEST, body, body_len, true,
                                                        packet, sizeof packet, &packet_len) == AA_BTBOOT_OK);
    check("pack vector", bytes_are(packet, packet_len, "001000010a0931302e302e322e313010a829"));

    uint16_t message_id = 0u;
    const uint8_t *unpacked = NULL;
    size_t unpacked_len = 0u;
    size_t consumed = 0u;
    check("unpack", aa_btboot_unpack(packet, packet_len, true, &message_id, &unpacked,
                                     &unpacked_len, &consumed) == AA_BTBOOT_OK);
    check("unpack id", message_id == AA_BTBOOT_MSG_START_REQUEST);
    check("unpack body", unpacked_len == body_len && memcmp(unpacked, body, body_len) == 0);
    check("unpack consumed", consumed == packet_len);

    /* The other reading: the length covers only the body. */
    check("pack body-only", aa_btboot_pack(AA_BTBOOT_MSG_START_REQUEST, body, body_len, false,
                                           packet, sizeof packet, &packet_len) == AA_BTBOOT_OK);
    check("pack body-only vector", bytes_are(packet, packet_len, "000e00010a0931302e302e322e313010a829"));
    check("unpack body-only", aa_btboot_unpack(packet, packet_len, false, &message_id, &unpacked,
                                               &unpacked_len, &consumed) == AA_BTBOOT_OK);
    check("unpack body-only body", unpacked_len == body_len && memcmp(unpacked, body, body_len) == 0);
    check("unpack body-only consumed", consumed == packet_len);

    /* Reading the same bytes with the wrong convention is refused, not guessed. */
    uint8_t truncated[AA_BTBOOT_MAX_PACKET];
    memcpy(truncated, packet, packet_len - 1u);
    check("unpack truncated", aa_btboot_unpack(truncated, packet_len - 1u, false, &message_id,
                                               &unpacked, &unpacked_len, &consumed) ==
                                  AA_BTBOOT_ERR_LENGTH);
    check("unpack short buffer", aa_btboot_unpack(truncated, 3u, true, &message_id, &unpacked,
                                                  &unpacked_len, &consumed) == AA_BTBOOT_ERR_LENGTH);
    check("unpack zero length", aa_btboot_unpack(truncated, 2u, false, &message_id, &unpacked,
                                                 &unpacked_len, &consumed) == AA_BTBOOT_ERR_LENGTH);

    uint8_t tiny[4];
    check("pack small buffer", aa_btboot_pack(AA_BTBOOT_MSG_START_REQUEST, body, body_len, true,
                                              tiny, sizeof tiny, &packet_len) == AA_BTBOOT_ERR_BUFFER);
}

static void test_state_machine(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    uint8_t reply[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    size_t reply_len = 0u;

    aa_btboot_reset(&boot);
    default_info(&info);
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.0.2.10");
    start.port = 5288u;

    /* Bluetooth announces the endpoint before Wi-Fi is ready. AP credentials
       * are supplied later, before the phone's InfoRequest is answered. */
      check("begin before AP credentials", aa_btboot_begin(&boot, &start, packet,
                                                            sizeof packet, &packet_len) == AA_BTBOOT_OK);
    check("begin state", boot.state == AA_BTBOOT_START_SENT);
    check("begin packet", bytes_are(packet, packet_len, "000e00010a0931302e302e322e313010a829"));
    check("begin twice", aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) ==
                             AA_BTBOOT_ERR_STATE);

    /* Stage 2: the phone accepts. */
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = hex_to_bytes("0800", body, sizeof body);
    check("start response", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len,
                                                reply, sizeof reply, &reply_len) == AA_BTBOOT_OK);
    check("start response state", boot.state == AA_BTBOOT_AWAIT_INFO && reply_len == 0u);

    /* The AP may still be coming up; do not answer without current credentials. */
    check("info request waits for credentials",
            aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, reply,
                                sizeof reply, &reply_len) == AA_BTBOOT_ERR_STATE);
      check("credentials after start request", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
      /* Stage 3 and 4: the phone asks, we answer with the credentials. */
      check("info request", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, reply,
                                              sizeof reply, &reply_len) == AA_BTBOOT_OK);
    check("info response state", boot.state == AA_BTBOOT_INFO_SENT);
    check("info response packet header",
          reply_len > 4u && reply[0] == 0x00u && reply[1] == 0x2eu && reply[2] == 0x00u &&
              reply[3] == 0x03u);
    check("info response ssid", bytes_are(reply + 4u, 12u, "0a0a53434f555247452d4141"));
    check("info response key", bytes_are(reply + 16u, 13u, "120b7465737470617373313233"));
    check("info response bssid", bytes_are(reply + 29u, 19u, "1a1144433a41363a33323a45373a35413a4645"));
    check("info response security", bytes_are(reply + 48u, 2u, "2008"));
    check("vendor info response omits unrecognized field 5", reply_len == 50u);

    /* Stage 5: the phone joined the access point. */
    body_len = hex_to_bytes("0800", body, sizeof body);
    check("connect status", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_CONNECT_STATUS, body, body_len,
                                                reply, sizeof reply, &reply_len) == AA_BTBOOT_OK);
    check("connected", boot.state == AA_BTBOOT_CONNECTED);
}

static void test_owner_observed_wpp_sequence(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    uint8_t reply[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    size_t reply_len = 0u;
    uint16_t message_id = 0u;
    const uint8_t *body = NULL;
    size_t body_len = 0u;
    size_t consumed = 0u;

    /* Synthetic fixture from the owner-published capture summary, not copied
     * capture bytes or vehicle credentials. WPP length excludes the message ID. */
    const uint8_t start_response[] = {0x00u, 0x02u, 0x00u, 0x07u, 0x18u, 0x00u};
    const uint8_t info_request[] = {0x00u, 0x00u, 0x00u, 0x02u};
    const uint8_t connect_status[] = {0x00u, 0x02u, 0x00u, 0x06u, 0x08u, 0x00u};

    aa_btboot_reset(&boot);
    default_info(&info);
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "192.0.2.1");
    start.port = 5288u;
    check("owner sequence credentials", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    check("owner sequence begin", aa_btboot_begin(&boot, &start, packet, sizeof packet,
                                                   &packet_len) == AA_BTBOOT_OK);
    check("owner sequence body-only request header",
          packet_len > 4u && packet[0] == 0x00u && packet[1] == (uint8_t)(packet_len - 4u) &&
              packet[2] == 0x00u && packet[3] == AA_BTBOOT_MSG_START_REQUEST);

    check("owner sequence start response parse",
          aa_btboot_unpack(start_response, sizeof start_response, false, &message_id, &body,
                           &body_len, &consumed) == AA_BTBOOT_OK &&
              consumed == sizeof start_response && message_id == AA_BTBOOT_MSG_START_RESPONSE &&
              body_len == 2u);
    check("owner sequence start response field3",
          aa_btboot_on_packet(&boot, message_id, body, body_len, reply, sizeof reply,
                              &reply_len) == AA_BTBOOT_OK &&
              aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_GUIDE);

    check("owner sequence info request parse",
          aa_btboot_unpack(info_request, sizeof info_request, false, &message_id, &body,
                           &body_len, &consumed) == AA_BTBOOT_OK &&
              consumed == sizeof info_request && message_id == AA_BTBOOT_MSG_INFO_REQUEST &&
              body_len == 0u);
    check("owner sequence info response",
          aa_btboot_on_packet(&boot, message_id, body, body_len, reply, sizeof reply,
                              &reply_len) == AA_BTBOOT_OK && reply_len > 4u &&
              reply[0] == 0x00u && reply[1] == (uint8_t)(reply_len - 4u) &&
              reply[2] == 0x00u && reply[3] == AA_BTBOOT_MSG_INFO_RESPONSE);

    check("owner sequence connect status parse",
          aa_btboot_unpack(connect_status, sizeof connect_status, false, &message_id, &body,
                           &body_len, &consumed) == AA_BTBOOT_OK &&
              consumed == sizeof connect_status && message_id == AA_BTBOOT_MSG_CONNECT_STATUS &&
              body_len == 2u);
    check("owner sequence connected",
          aa_btboot_on_packet(&boot, message_id, body, body_len, reply, sizeof reply,
                              &reply_len) == AA_BTBOOT_OK &&
              boot.state == AA_BTBOOT_CONNECTED && reply_len == 0u);
}

static void test_wpp_v41_sequence(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    uint8_t reply[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    size_t reply_len = 0u;

    const uint8_t bad_version_response[] = {0x0au, 0x04u, 0x01u};
    const uint8_t version_response[] = {
        0x08u, 0x04u, 0x10u, 0x01u, 0x20u, 0x00u
    };
    const uint8_t start_response[] = {0x18u, 0x00u};
    const uint8_t connect_status[] = {0x08u, 0x00u};

    aa_btboot_reset(&boot);
    default_info(&info);
    info.ap_type = AA_BTBOOT_AP_STATIC;
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.42.0.1");
    start.port = 5277u;
    check("wpp41 credentials", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    check("wpp41 begin", aa_btboot_begin_wpp41(&boot, &start, 5180u,
                                                packet, sizeof packet,
                                                &packet_len) == AA_BTBOOT_OK &&
                             boot.state == AA_BTBOOT_VERSION_SENT);
    check("wpp41 version request vector",
          bytes_are(packet, packet_len,
                   "001a00040804100118002202bc28320e0a0931302e34322e302e31109d29"));

    check("wpp41 reject malformed version response",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_VERSION_RESPONSE,
                              bad_version_response, sizeof bad_version_response,
                              reply, sizeof reply, &reply_len) == AA_BTBOOT_ERR_FIELD &&
              boot.state == AA_BTBOOT_VERSION_SENT);
    aa_btboot refused = boot;
    const uint8_t no_channels[] = {0x20, 0xf8, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01};
    check("wpp41 reports -8 and does not send start",
          aa_btboot_on_packet(&refused, AA_BTBOOT_MSG_VERSION_RESPONSE,
                              no_channels, sizeof no_channels, reply, sizeof reply,
                              &reply_len) == AA_BTBOOT_ERR_REFUSED && !reply_len &&
          refused.state == AA_BTBOOT_FAILED && refused.version_status_known &&
          refused.version_status == -8);
    check("wpp41 version response creates start request",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_VERSION_RESPONSE,
                              version_response, sizeof version_response,
                              reply, sizeof reply, &reply_len) == AA_BTBOOT_OK &&
              boot.state == AA_BTBOOT_START_SENT &&
              bytes_are(reply, reply_len,
                  "005300010a0931302e34322e302e31109d291800220e0a0931302e34322e302e31109d292a31"
                  "0a0a53434f555247452d4141120b74657374706173733132331a1144433a41363a33323a45373a"
                  "35413a4645200830bc28"));

    check("wpp41 start accepted", aa_btboot_on_packet(
              &boot, AA_BTBOOT_MSG_START_RESPONSE, start_response,
              sizeof start_response, reply, sizeof reply, &reply_len) == AA_BTBOOT_OK &&
              boot.state == AA_BTBOOT_AWAIT_INFO);
    check("wpp41 info request replies with static marker", aa_btboot_on_packet(
              &boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, reply, sizeof reply,
              &reply_len) == AA_BTBOOT_OK && reply_len >= 2u &&
              reply[reply_len - 2u] == 0x28u && reply[reply_len - 1u] == 0u &&
              boot.state == AA_BTBOOT_INFO_SENT);
    check("wpp41 connect status accepted", aa_btboot_on_packet(
              &boot, AA_BTBOOT_MSG_CONNECT_STATUS, connect_status,
              sizeof connect_status, reply, sizeof reply, &reply_len) == AA_BTBOOT_OK &&
              boot.state == AA_BTBOOT_CONNECTED);
}

static void test_refusals(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    uint8_t reply[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    size_t reply_len = 0u;
    uint8_t body[AA_BTBOOT_MAX_BODY];

    aa_btboot_reset(&boot);
    default_info(&info);
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.0.2.10");
    start.port = 5288u;
    (void)aa_btboot_set_credentials(&boot, &info);
    (void)aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len);

    /* The phone says no. */
    size_t body_len = hex_to_bytes("0801", body, sizeof body);
    check("refused start", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len,
                                               reply, sizeof reply, &reply_len) ==
                               AA_BTBOOT_ERR_REFUSED);
    check("refused state", boot.state == AA_BTBOOT_FAILED);

    /* Out of order messages are a state error, not a guess. */
    aa_btboot_reset(&boot);
    (void)aa_btboot_set_credentials(&boot, &info);
    check("info before start", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u,
                                                   reply, sizeof reply, &reply_len) ==
                                   AA_BTBOOT_ERR_STATE);
    (void)aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len);
    check("connect before info", aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_CONNECT_STATUS, NULL, 0u,
                                                     reply, sizeof reply, &reply_len) ==
                                     AA_BTBOOT_ERR_STATE);

    /* An unknown message id is tolerated and counted. */
    check("unknown message", aa_btboot_on_packet(&boot, 0x0055u, NULL, 0u, reply, sizeof reply,
                                                 &reply_len) == AA_BTBOOT_OK);
    check("unknown counted", boot.ignored == 1u);

    /* A body with no status-shaped field at all is a field error. */
    body_len = hex_to_bytes("0a0141", body, sizeof body);
    check("start response without status",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_ERR_FIELD);

    /* A varint at field 2 is the APK's status location: it is read, it is not a
     * field error, and the numbering is adopted from it. */
    body_len = hex_to_bytes("1001", body, sizeof body);
    check("apk-style status is read",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_ERR_REFUSED);
    check("apk numbering adopted", aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_APK);

    /* Vendor MessageStatus is signed int32; the 10-byte protobuf varint for -1
       * is a real refusal, not a malformed/oversized integer. */
    aa_btboot_reset(&boot);
    (void)aa_btboot_set_credentials(&boot, &info);
    (void)aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len);
    body_len = hex_to_bytes("0a0931302e302e322e313010a82918ffffffffffffffffff01",
                            body, sizeof body);
    check("vendor negative status is parsed as refusal",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_ERR_REFUSED);
}

static void test_field_numbering(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    uint8_t reply[AA_BTBOOT_MAX_PACKET];
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t packet_len = 0u;
    size_t reply_len = 0u;
    size_t body_len = 0u;

    default_info(&info);
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.0.2.10");
    start.port = 5288u;

    /* The vendor/guide numbering is the default for StartRequest and InfoResponse. */
    aa_btboot_reset(&boot);
    check("default numbering", aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_GUIDE);
    check("credentials for the default", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    check("vendor start request uses body-only length",
          aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) == AA_BTBOOT_OK &&
              bytes_are(packet, packet_len, "000e00010a0931302e302e322e313010a829"));
      body_len = hex_to_bytes("0a0931302e302e322e313010a8291800", body, sizeof body);
      check("vendor StartResponse field 3 overrides field-2 port",
            aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_OK);
      check("vendor status field 3 leaves outgoing numbering at 1",
            aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_GUIDE);
      check("vendor schema info response uses field 1",
            aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_OK && reply[4] == 0x0au);

    /* Pinned APK numbering: every field moves up by one. */
    aa_btboot_reset(&boot);
    check("credentials for apk", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    aa_btboot_set_field_offset(&boot, AA_BTBOOT_FIELDS_APK);
    check("pinned apk", aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_APK);
    check("apk start request keeps the alternative field offset",
          aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) == AA_BTBOOT_OK &&
              bytes_are(packet, packet_len, "000e0001120931302e302e322e313018a829"));

    /* Adoption: a start response with SUCCESS (12) at field 4 flips the session,
     * and the info response then carries ssid at field 2. */
    aa_btboot_reset(&boot);
    check("credentials for adoption", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    check("begin before adoption",
          aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) == AA_BTBOOT_OK);
    body_len = hex_to_bytes("200c", body, sizeof body);
    check("apk success understood",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_OK);
    check("apk adopted", aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_APK);
    check("info request answered",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u, reply, sizeof reply,
                              &reply_len) == AA_BTBOOT_OK &&
              reply_len > 6u && reply[4] == 0x12u);
    /* Connect status also lands at field 2 in the APK numbering. */
    body_len = hex_to_bytes("100c", body, sizeof body);
    check("connect accepted",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_CONNECT_STATUS, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_OK &&
              boot.state == AA_BTBOOT_CONNECTED);

    /* Pinned guide numbering refuses to follow: 12 is not success there. */
    aa_btboot_reset(&boot);
    check("credentials for pinned guide",
          aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    aa_btboot_set_field_offset(&boot, AA_BTBOOT_FIELDS_GUIDE);
    check("begin pinned guide",
          aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) == AA_BTBOOT_OK);
    body_len = hex_to_bytes("200c", body, sizeof body);
    check("pinned guide refuses the apk answer",
          aa_btboot_on_packet(&boot, AA_BTBOOT_MSG_START_RESPONSE, body, body_len, reply,
                              sizeof reply, &reply_len) == AA_BTBOOT_ERR_REFUSED &&
              aa_btboot_field_offset(&boot) == AA_BTBOOT_FIELDS_GUIDE);
}

static void test_credential_validation(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_reset(&boot);

    default_info(&info);
    info.key[0] = '\0';
    check("short key", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_ERR_FIELD);

    default_info(&info);
    info.ssid[0] = '\0';
    check("empty ssid", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_ERR_FIELD);

    default_info(&info);
    strcpy(info.bssid, "dc:a6:32:e7:5a:fe");
    check("lowercase bssid", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_ERR_FIELD);

    default_info(&info);
    info.security_mode = 4u;
    check("wrong security", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_ERR_FIELD);

    default_info(&info);
    info.ap_type = 5u;
    check("wrong ap type", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_ERR_FIELD);

    default_info(&info);
    check("valid credentials", aa_btboot_set_credentials(&boot, &info) == AA_BTBOOT_OK);
    check("credentials flag", boot.credentials_set);

    /* Start address validation. */
    aa_btboot_start start;
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.0.2.10");
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    start.port = 0u;
    aa_btboot_reset(&boot);
    (void)aa_btboot_set_credentials(&boot, &info);
    check("zero port", aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) ==
                           AA_BTBOOT_ERR_FIELD);
    start.port = 5288u;
    strcpy(start.ip, "10.0.2.300.1.2");
    check("bad ip", aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) ==
                        AA_BTBOOT_ERR_FIELD);
    strcpy(start.ip, "10.0.2.10");
    check("good ip", aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) ==
                         AA_BTBOOT_OK);

    check("state names", strcmp(aa_btboot_state_name(AA_BTBOOT_CONNECTED), "connected") == 0);
    check("status names", strcmp(aa_btboot_status_name(AA_BTBOOT_ERR_REFUSED), "refused") == 0);
}

static void test_modern_wpp_codecs(void)
{
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;

    aa_btboot_version_request request;
    memset(&request, 0, sizeof request);
    request.major_version = 1u;
    request.minor_version = 0u;
    request.wifi_channel_preference = 1u; /* 5 GHz only */
    request.supported_channels[0] = 149u;
    request.supported_channels_count = 1u;
    check("modern WifiVersionRequest pack",
          aa_btboot_pack_version_request(&request, false, packet, sizeof packet,
                                         &packet_len) == AA_BTBOOT_OK);
    check("modern WifiVersionRequest vector",
          bytes_are(packet, packet_len, "00090004080110001801209501"));
    check("modern WifiVersionRequest frame length includes id",
          aa_btboot_pack_version_request(&request, true, packet, sizeof packet,
                                         &packet_len) == AA_BTBOOT_OK &&
              bytes_are(packet, packet_len, "000b0004080110001801209501"));

    uint8_t response_body[AA_BTBOOT_MAX_BODY];
    const size_t response_body_len =
        hex_to_bytes("080110001a0158200c28013200", response_body, sizeof response_body);
    uint8_t response_packet[AA_BTBOOT_MAX_PACKET];
    size_t response_packet_len = 0u;
    check("modern response frame",
          aa_btboot_pack(AA_BTBOOT_MSG_VERSION_RESPONSE, response_body, response_body_len,
                         false, response_packet, sizeof response_packet,
                         &response_packet_len) == AA_BTBOOT_OK);
    aa_btboot_version_response response;
    size_t consumed = 0u;
    check("modern WifiVersionResponse decode",
          aa_btboot_unpack_version_response(response_packet, response_packet_len, false,
                                            &response, &consumed) == AA_BTBOOT_OK);
    check("modern version fields",
          response.has_major_version && response.major_version == 1u &&
              response.has_minor_version && response.minor_version == 0u &&
              response.has_version_status && response.version_status == 12u &&
              response.has_selected_channel_type && response.selected_wifi_channel_type == 1u &&
              strcmp(response.device_serial, "X") == 0 && consumed == response_packet_len);
    check("wrong WPP response id refused",
          aa_btboot_unpack_version_response(packet, packet_len, true, &response, &consumed) ==
              AA_BTBOOT_ERR_REFUSED);

    aa_btboot_setup_info setup;
    memset(&setup, 0, sizeof setup);
    setup.major_version = 1u;
    setup.minor_version = 0u;
    setup.setup_token[0] = 0xAAu;
    setup.setup_token[1] = 0xBBu;
    setup.setup_token_len = 2u;
    strcpy(setup.ip, "10.42.0.1");
    setup.port = 5288u;
    default_info(&setup.access_point);
    setup.supported_channels[0] = 149u;
    setup.supported_channels_count = 1u;
    check("modern WifiSetupInfo pack",
          aa_btboot_pack_setup_info(&setup, false, packet, sizeof packet, &packet_len) ==
              AA_BTBOOT_OK);
    check("modern WifiSetupInfo vector",
          bytes_are(packet, packet_len,
                    "004b000b080110001a02aabb220e0a0931302e34322e302e3110a829"
                    "2a310a0a53434f555247452d4141121144433a41363a33323a45373a35413a4645"
                    "1a0b74657374706173733132332008309501"));
    setup.setup_token_len = 0u;
    check("modern setup token is never guessed",
          aa_btboot_pack_setup_info(&setup, false, packet, sizeof packet, &packet_len) ==
              AA_BTBOOT_ERR_FIELD);
}

static void test_framing_switch(void)
{
    aa_btboot boot;
    aa_btboot_info info;
    aa_btboot_start start;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;

    aa_btboot_reset(&boot);
    default_info(&info);
    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.0.2.10");
    start.port = 5288u;
    (void)aa_btboot_set_credentials(&boot, &info);

    check("default framing is body-only", !boot.length_includes_message_id);
    check("framing begin", aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) ==
                               AA_BTBOOT_OK);
    check("framing body-only packet",
          bytes_are(packet, packet_len, "000e00010a0931302e302e322e313010a829"));
}

int main(void)
{
    test_bssid();
    test_framing();
    test_state_machine();
    test_owner_observed_wpp_sequence();
    test_wpp_v41_sequence();
    test_refusals();
    test_credential_validation();
    test_field_numbering();
    test_modern_wpp_codecs();
    test_framing_switch();

    if (g_failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("aa_btboot: all checks passed\n");
    return 0;
}
