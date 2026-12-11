/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Wireless bootstrap codec implementation.  See aa_btboot.h for the pinned
 * packet table, the two named guesses and the local policy.
 */
#include "aa_btboot.h"

#include <string.h>

#include "aa_proto.h"

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_be16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)(value & 0xFFu);
}

static bool ip_text_usable(const char *ip)
{
    if (ip == NULL)
        return false;
    const size_t len = strlen(ip);
    if (len == 0u || len > AA_BTBOOT_MAX_IP)
        return false;
    size_t dots = 0u;
    for (size_t i = 0u; i < len; i++) {
        const char c = ip[i];
        if (c == '.') {
            dots++;
            if (i == 0u || i + 1u == len || ip[i - 1u] == '.')
                return false;
            continue;
        }
        if (c < '0' || c > '9')
            return false;
    }
    return dots == 3u;
}

bool aa_btboot_bssid_text(const uint8_t mac[6], char out[AA_BTBOOT_BSSID_LEN + 1u])
{
    static const char hex[] = "0123456789ABCDEF";
    if (mac == NULL || out == NULL)
        return false;
    size_t at = 0u;
    for (size_t i = 0u; i < 6u; i++) {
        out[at++] = hex[(mac[i] >> 4) & 0x0Fu];
        out[at++] = hex[mac[i] & 0x0Fu];
        if (i != 5u)
            out[at++] = ':';
    }
    out[at] = '\0';
    return true;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

aa_btboot_status aa_btboot_bssid_parse(const char *text, uint8_t mac[6])
{
    if (text == NULL || mac == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (strlen(text) != AA_BTBOOT_BSSID_LEN)
        return AA_BTBOOT_ERR_FIELD;
    for (size_t i = 0u; i < 6u; i++) {
        const int hi = hex_value(text[i * 3u]);
        const int lo = hex_value(text[i * 3u + 1u]);
        if (hi < 0 || lo < 0)
            return AA_BTBOOT_ERR_FIELD;
        if (i != 5u && text[i * 3u + 2u] != ':')
            return AA_BTBOOT_ERR_FIELD;
        mac[i] = (uint8_t)((hi << 4) | lo);
    }
    return AA_BTBOOT_OK;
}

static aa_btboot_status validate_info(const aa_btboot_info *info)
{
    if (info == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    const size_t ssid_len = strlen(info->ssid);
    if (ssid_len == 0u || ssid_len > AA_BTBOOT_MAX_SSID)
        return AA_BTBOOT_ERR_FIELD;
    const size_t key_len = strlen(info->key);
    if (key_len < AA_BTBOOT_MIN_KEY || key_len > AA_BTBOOT_MAX_KEY)
        return AA_BTBOOT_ERR_FIELD;
    uint8_t mac[6];
    if (aa_btboot_bssid_parse(info->bssid, mac) != AA_BTBOOT_OK)
        return AA_BTBOOT_ERR_FIELD;
    if (info->security_mode != AA_BTBOOT_SECURITY_WPA2_PERSONAL)
        return AA_BTBOOT_ERR_FIELD;
    if (info->ap_type != AA_BTBOOT_AP_STATIC && info->ap_type != AA_BTBOOT_AP_DYNAMIC)
        return AA_BTBOOT_ERR_FIELD;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_pack(uint16_t message_id, const uint8_t *body, size_t body_len,
                                bool length_includes_message_id, uint8_t *out, size_t out_cap,
                                size_t *out_len)
{
    if (out == NULL || out_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (body == NULL && body_len != 0u)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (body_len > AA_BTBOOT_MAX_BODY)
        return AA_BTBOOT_ERR_LENGTH;
    if (out_cap < AA_BTBOOT_HEADER_LEN + body_len)
        return AA_BTBOOT_ERR_BUFFER;

    write_be16(out, (uint16_t)(length_includes_message_id ? body_len + 2u : body_len));
    write_be16(out + 2u, message_id);
    if (body_len != 0u)
        memcpy(out + AA_BTBOOT_HEADER_LEN, body, body_len);
    *out_len = AA_BTBOOT_HEADER_LEN + body_len;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_unpack(const uint8_t *buf, size_t len,
                                  bool length_includes_message_id, uint16_t *message_id,
                                  const uint8_t **body, size_t *body_len, size_t *consumed)
{
    if (buf == NULL || message_id == NULL || body == NULL || body_len == NULL || consumed == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (len < AA_BTBOOT_HEADER_LEN)
        return AA_BTBOOT_ERR_LENGTH;

    const uint16_t declared = read_be16(buf);
    const size_t minimum = length_includes_message_id ? 2u : 0u;
    if ((size_t)declared < minimum)
        return AA_BTBOOT_ERR_LENGTH;

    const size_t need = length_includes_message_id ? (size_t)declared + 2u
                                                  : (size_t)declared + AA_BTBOOT_HEADER_LEN;
    if (len < need)
        return AA_BTBOOT_ERR_LENGTH;

    *message_id = read_be16(buf + 2u);
    *body = buf + AA_BTBOOT_HEADER_LEN;
    *body_len = length_includes_message_id ? (size_t)declared - 2u : (size_t)declared;
    *consumed = need;
    return AA_BTBOOT_OK;
}

void aa_btboot_set_framing(aa_btboot *boot, bool length_includes_message_id)
{
    if (boot == NULL)
        return;
    boot->length_includes_message_id = length_includes_message_id;
}

static aa_btboot_status encode_start_body(const aa_btboot_start *start, uint8_t offset,
                                          uint8_t *body, size_t body_cap, size_t *body_len)
{
    if (start == NULL || body == NULL || body_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (!ip_text_usable(start->ip))
        return AA_BTBOOT_ERR_FIELD;
    if (start->port == 0u || start->port > 65535u)
        return AA_BTBOOT_ERR_FIELD;

    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, body_cap);
    if (aa_proto_put_string_field(&writer, 1u + offset, start->ip) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    if (aa_proto_put_varint_field(&writer, 2u + offset, start->port) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    *body_len = aa_proto_writer_len(&writer);
    return AA_BTBOOT_OK;
}

static aa_btboot_status encode_wpp41_version_body(const aa_btboot_start *start, uint32_t mhz,
                                                  uint8_t *body, size_t body_cap,
                                                  size_t *body_len)
{
    if (start == NULL || body == NULL || body_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (!ip_text_usable(start->ip) || start->port == 0u || start->port > 65535u)
        return AA_BTBOOT_ERR_FIELD;

    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, body_cap);
    if (aa_proto_put_varint_field(&writer, 1u, 4u) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, 1u) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    const uint8_t channel[] = { (uint8_t)((mhz & 0x7fu) | 0x80u), (uint8_t)(mhz >> 7) };
    if (aa_proto_put_varint_field(&writer, 3u, mhz < 3000u ? 1u : 0u) != AA_PROTO_OK ||
        aa_proto_put_len_field(&writer, 4u, channel, sizeof channel) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    size_t endpoint_marker = 0u;
    if (aa_proto_begin_message(&writer, 6u, &endpoint_marker) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 1u, start->ip) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, start->port) != AA_PROTO_OK ||
        aa_proto_end_message(&writer, endpoint_marker) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    *body_len = aa_proto_writer_len(&writer);
    return AA_BTBOOT_OK;
}

static aa_btboot_status validate_wpp41_version_response(aa_btboot *boot, const uint8_t *body,
                                                            size_t body_len)
{
    if (body == NULL && body_len != 0u)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (body_len > AA_BTBOOT_MAX_BODY)
        return AA_BTBOOT_ERR_LENGTH;
    aa_proto_iter iter;
    aa_proto_iter_init(&iter, body, body_len);
    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status next = aa_proto_next(&iter, &field, &wire);
        if (next == AA_PROTO_END)
            return AA_BTBOOT_OK;
        if (next != AA_PROTO_OK) return AA_BTBOOT_ERR_FIELD;
        if (field == 4u) {
            uint64_t value;
            if (wire != AA_PROTO_WIRE_VARINT || boot->version_status_known ||
                aa_proto_read_varint(&iter, &value) != AA_PROTO_OK ||
                (value > INT32_MAX && value < UINT64_MAX - INT32_MAX))
                return AA_BTBOOT_ERR_FIELD;
            boot->version_status_known = true;
            boot->version_status = value <= INT32_MAX ? (int32_t)value :
                -1 - (int32_t)(UINT64_MAX - value);
        } else if (aa_proto_skip(&iter, wire) != AA_PROTO_OK) {
            return AA_BTBOOT_ERR_FIELD;
        }
    }
}

static aa_btboot_status encode_wpp41_start_body(const aa_btboot_start *start,
                                                const aa_btboot_info *info,
                                                uint32_t ap_channel_mhz,
                                                uint8_t *body, size_t body_cap,
                                                size_t *body_len)
{
    if (start == NULL || body == NULL || body_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    const aa_btboot_status valid = validate_info(info);
    if (valid != AA_BTBOOT_OK)
        return valid;
    if (!ip_text_usable(start->ip) || start->port == 0u || start->port > 65535u ||
        ap_channel_mhz < 2412u || ap_channel_mhz > 7125u)
        return AA_BTBOOT_ERR_FIELD;

    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, body_cap);
    if (aa_proto_put_string_field(&writer, 1u, start->ip) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, start->port) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 3u, 0u) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;

    size_t endpoint_marker = 0u;
    if (aa_proto_begin_message(&writer, 4u, &endpoint_marker) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 1u, start->ip) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, start->port) != AA_PROTO_OK ||
        aa_proto_end_message(&writer, endpoint_marker) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;

    size_t ap_marker = 0u;
    if (aa_proto_begin_message(&writer, 5u, &ap_marker) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 1u, info->ssid) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 2u, info->key) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 3u, info->bssid) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 4u, info->security_mode) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 6u, ap_channel_mhz) != AA_PROTO_OK ||
        aa_proto_end_message(&writer, ap_marker) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    *body_len = aa_proto_writer_len(&writer);
    return AA_BTBOOT_OK;
}

static aa_btboot_status encode_info_body(const aa_btboot_info *info, uint8_t offset,
                                         bool include_ap_type, uint8_t *body,
                                         size_t body_cap, size_t *body_len)
{
    const aa_btboot_status valid = validate_info(info);
    if (valid != AA_BTBOOT_OK)
        return valid;
    if (body == NULL || body_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;

    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, body_cap);
    if (aa_proto_put_string_field(&writer, 1u + offset, info->ssid) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    if (aa_proto_put_string_field(&writer, 2u + offset, info->key) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    if (aa_proto_put_string_field(&writer, 3u + offset, info->bssid) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    if (aa_proto_put_varint_field(&writer, 4u + offset, info->security_mode) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    /* The shipped vendor WifiInfoResponse contains fields 1..4 only. Keep the
     * guide/APK access_point_type extension on the explicit shifted schema. */
    if ((include_ap_type || offset == AA_BTBOOT_FIELDS_APK) &&
        aa_proto_put_varint_field(&writer, 5u + offset, info->ap_type) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    *body_len = aa_proto_writer_len(&writer);
    return AA_BTBOOT_OK;
}

/* Status enum fields are signed int32 protobuf varints: negative vendor status
 * values are sign-extended to 64 bits.  Keep the bits for comparison/logging, but
 * reject unrelated values outside the int32 range. */
static bool status_varint_int32(uint64_t encoded, uint32_t *value)
{
    if (value == NULL) return false;
    if (encoded > UINT32_MAX &&
        ((encoded >> 32) != UINT32_MAX || (encoded & 0x80000000u) == 0u))
        return false;
    *value = (uint32_t)encoded;
    return true;
}

/* The shipped receiver's WifiStartResponse schema uses status field 3; its
 * WifiConnectStatus schema uses field 1.  Field 3 is authoritative for START
 * responses even when field 2 is present.  Fields 1/2/4 retain compatibility
 * with the published guide/APK layouts, but field 3 does not shift the numbering
 * used by the outgoing StartRequest and InfoResponse bodies. */
static aa_btboot_status decode_status(uint16_t message_id, const uint8_t *body, size_t body_len,
                                      uint8_t expected, uint32_t *status, uint8_t *detected)
{
    uint32_t value_one = 0u;
    uint32_t value_two = 0u;
    uint32_t value_three = 0u;
    uint32_t value_four = 0u;
    bool seen_one = false;
    bool seen_two = false;
    bool seen_three = false;
    bool seen_four = false;

    if (body == NULL && body_len != 0u)
        return AA_BTBOOT_ERR_ARGUMENT;
    if (status == NULL || detected == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;

    aa_proto_iter iter;
    aa_proto_iter_init(&iter, body, body_len);
    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status proto_status = aa_proto_next(&iter, &field, &wire);
        if (proto_status == AA_PROTO_END)
            break;
        if (proto_status != AA_PROTO_OK)
            return AA_BTBOOT_ERR_FIELD;
        if ((field == 1u || field == 2u || field == 3u || field == 4u) &&
            wire == AA_PROTO_WIRE_VARINT) {
            uint64_t encoded = 0u;
            uint32_t value = 0u;
            if (aa_proto_read_varint(&iter, &encoded) != AA_PROTO_OK ||
                !status_varint_int32(encoded, &value))
                return AA_BTBOOT_ERR_FIELD;
            if (field == 1u) {
                value_one = value;
                seen_one = true;
            } else if (field == 2u) {
                value_two = value;
                seen_two = true;
            } else if (field == 3u) {
                value_three = value;
                seen_three = true;
            } else {
                value_four = value;
                seen_four = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_BTBOOT_ERR_FIELD;
    }

    if (message_id == AA_BTBOOT_MSG_START_RESPONSE && seen_three) {
        *status = value_three;
        *detected = AA_BTBOOT_FIELDS_GUIDE;
        return AA_BTBOOT_OK;
    }
    if (expected == AA_BTBOOT_FIELDS_APK) {
        if (seen_four) {
            *status = value_four;
            *detected = AA_BTBOOT_FIELDS_APK;
            return AA_BTBOOT_OK;
        }
        if (seen_two) {
            *status = value_two;
            *detected = AA_BTBOOT_FIELDS_APK;
            return AA_BTBOOT_OK;
        }
    }
    if (seen_one) {
        *status = value_one;
        *detected = AA_BTBOOT_FIELDS_GUIDE;
        return AA_BTBOOT_OK;
    }
    if (seen_four) {
        *status = value_four;
        *detected = AA_BTBOOT_FIELDS_APK;
        return AA_BTBOOT_OK;
    }
    if (seen_two) {
        *status = value_two;
        *detected = AA_BTBOOT_FIELDS_APK;
        return AA_BTBOOT_OK;
    }

    return AA_BTBOOT_ERR_FIELD;
}

/* The vendor and guide use status 0; the published APK alternative uses 12. */
static bool status_is_success(uint8_t offset, uint32_t status)
{
    if (status == (uint32_t)AA_BTBOOT_STATUS_SUCCESS_GUIDE)
        return true;
    return offset == AA_BTBOOT_FIELDS_APK && status == (uint32_t)AA_BTBOOT_STATUS_SUCCESS_APK;
}

void aa_btboot_set_field_offset(aa_btboot *boot, uint8_t offset)
{
    if (boot == NULL || offset > AA_BTBOOT_FIELDS_APK)
        return;
    boot->field_offset = offset;
    boot->field_offset_pinned = true;
}

uint8_t aa_btboot_field_offset(const aa_btboot *boot)
{
    return boot == NULL ? (uint8_t)AA_BTBOOT_FIELDS_GUIDE : boot->field_offset;
}

void aa_btboot_reset(aa_btboot *boot)
{
    if (boot == NULL)
        return;
    memset(boot, 0, sizeof *boot);
    boot->state = AA_BTBOOT_IDLE;
    boot->length_includes_message_id = false;
}

aa_btboot_status aa_btboot_set_credentials(aa_btboot *boot, const aa_btboot_info *info)
{
    if (boot == NULL || info == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    const aa_btboot_status valid = validate_info(info);
    if (valid != AA_BTBOOT_OK) {
        boot->errors++;
        return valid;
    }
    boot->info = *info;
    boot->credentials_set = true;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_begin(aa_btboot *boot, const aa_btboot_start *start, uint8_t *packet,
                                 size_t packet_cap, size_t *packet_len)
{
    if (boot == NULL || start == NULL || packet == NULL || packet_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *packet_len = 0u;
    if (boot->state != AA_BTBOOT_IDLE)
        return AA_BTBOOT_ERR_STATE;
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = 0u;
    const aa_btboot_status encoded =
        encode_start_body(start, boot->field_offset, body, sizeof body, &body_len);
    if (encoded != AA_BTBOOT_OK) {
        boot->errors++;
        return encoded;
    }
    const aa_btboot_status packed =
        aa_btboot_pack(AA_BTBOOT_MSG_START_REQUEST, body, body_len,
                       boot->length_includes_message_id, packet, packet_cap, packet_len);
    if (packed != AA_BTBOOT_OK) {
        boot->errors++;
        return packed;
    }
    boot->start = *start;
    boot->state = AA_BTBOOT_START_SENT;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_begin_wpp41(aa_btboot *boot,
                                       const aa_btboot_start *start,
                                       uint32_t ap_channel_mhz, uint8_t *packet,
                                       size_t packet_cap, size_t *packet_len)
{
    if (boot == NULL || start == NULL || packet == NULL || packet_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *packet_len = 0u;
    if (boot->state != AA_BTBOOT_IDLE)
        return AA_BTBOOT_ERR_STATE;
    if (!boot->credentials_set)
        return AA_BTBOOT_ERR_STATE;
    if (ap_channel_mhz < 2412u || ap_channel_mhz > 7125u)
        return AA_BTBOOT_ERR_FIELD;

    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = 0u;
    aa_btboot_status encoded = encode_wpp41_version_body(
        start, ap_channel_mhz, body, sizeof body, &body_len);
    if (encoded != AA_BTBOOT_OK) {
        boot->errors++;
        return encoded;
    }
    const aa_btboot_status packed = aa_btboot_pack(
        AA_BTBOOT_MSG_VERSION_REQUEST, body, body_len,
        boot->length_includes_message_id, packet, packet_cap, packet_len);
    if (packed != AA_BTBOOT_OK) {
        boot->errors++;
        return packed;
    }
    boot->start = *start;
    boot->wpp_v41 = true;
    boot->ap_channel_mhz = ap_channel_mhz;
    boot->field_offset = 0u;
    boot->field_offset_pinned = true;
    boot->state = AA_BTBOOT_VERSION_SENT;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_on_packet(aa_btboot *boot, uint16_t message_id, const uint8_t *body,
                                     size_t body_len, uint8_t *reply, size_t reply_cap,
                                     size_t *reply_len)
{
    if (boot == NULL || reply == NULL || reply_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *reply_len = 0u;

    switch (message_id) {
    case AA_BTBOOT_MSG_VERSION_RESPONSE: {
        if (!boot->wpp_v41) {
            boot->ignored++;
            return AA_BTBOOT_OK;
        }
        if (boot->state != AA_BTBOOT_VERSION_SENT)
            return AA_BTBOOT_ERR_STATE;
        boot->version_status_known = false;
        aa_btboot_status status = validate_wpp41_version_response(boot, body, body_len);
        if (status != AA_BTBOOT_OK) {
            boot->errors++;
            return status;
        }

        if (boot->version_status_known && boot->version_status != 0) {
            boot->state = AA_BTBOOT_FAILED;
            boot->errors++;
            return AA_BTBOOT_ERR_REFUSED;
        }
        uint8_t start_body[AA_BTBOOT_MAX_BODY];
        size_t start_body_len = 0u;
        status = encode_wpp41_start_body(&boot->start, &boot->info,
                                         boot->ap_channel_mhz, start_body,
                                         sizeof start_body, &start_body_len);
        if (status != AA_BTBOOT_OK) {
            boot->state = AA_BTBOOT_FAILED;
            boot->errors++;
            return status;
        }
        status = aa_btboot_pack(AA_BTBOOT_MSG_START_REQUEST, start_body,
                                start_body_len, boot->length_includes_message_id,
                                reply, reply_cap, reply_len);
        if (status != AA_BTBOOT_OK) {
            boot->errors++;
            return status;
        }
        boot->state = AA_BTBOOT_START_SENT;
        return AA_BTBOOT_OK;
    }

    case AA_BTBOOT_MSG_START_RESPONSE: {
        if (boot->state != AA_BTBOOT_START_SENT)
            return AA_BTBOOT_ERR_STATE;
        uint32_t status = 0u;
        uint8_t detected = boot->field_offset;
        if (decode_status(message_id, body, body_len, boot->field_offset, &status, &detected) !=
            AA_BTBOOT_OK) {
            boot->errors++;
            return AA_BTBOOT_ERR_FIELD;
        }
        /* The phone just told us which numbering it speaks; use its answer for
         * everything we send from here on. */
        if (!boot->field_offset_pinned)
            boot->field_offset = detected;
        if (!status_is_success(boot->field_offset, status)) {
            boot->state = AA_BTBOOT_FAILED;
            boot->errors++;
            return AA_BTBOOT_ERR_REFUSED;
        }
        boot->state = AA_BTBOOT_AWAIT_INFO;
        return AA_BTBOOT_OK;
    }

    case AA_BTBOOT_MSG_INFO_REQUEST: {
        if (boot->state != AA_BTBOOT_AWAIT_INFO || !boot->credentials_set)
            return AA_BTBOOT_ERR_STATE;
        uint8_t body_out[AA_BTBOOT_MAX_BODY];
        size_t body_out_len = 0u;
        const aa_btboot_status encoded = encode_info_body(&boot->info, boot->field_offset, boot->wpp_v41,
                                                         body_out, sizeof body_out,
                                                         &body_out_len);
        if (encoded != AA_BTBOOT_OK) {
            boot->state = AA_BTBOOT_FAILED;
            boot->errors++;
            return encoded;
        }
        const aa_btboot_status packed =
            aa_btboot_pack(AA_BTBOOT_MSG_INFO_RESPONSE, body_out, body_out_len,
                           boot->length_includes_message_id, reply, reply_cap, reply_len);
        if (packed != AA_BTBOOT_OK) {
            boot->errors++;
            return packed;
        }
        boot->state = AA_BTBOOT_INFO_SENT;
        return AA_BTBOOT_OK;
    }

    case AA_BTBOOT_MSG_CONNECT_STATUS: {
        if (boot->state != AA_BTBOOT_INFO_SENT)
            return AA_BTBOOT_ERR_STATE;
        uint32_t status = 0u;
        uint8_t detected = boot->field_offset;
        if (decode_status(message_id, body, body_len, boot->field_offset, &status, &detected) !=
            AA_BTBOOT_OK) {
            boot->errors++;
            return AA_BTBOOT_ERR_FIELD;
        }
        if (!boot->field_offset_pinned)
            boot->field_offset = detected;
        if (!status_is_success(boot->field_offset, status)) {
            boot->state = AA_BTBOOT_FAILED;
            boot->errors++;
            return AA_BTBOOT_ERR_REFUSED;
        }
        boot->state = AA_BTBOOT_CONNECTED;
        return AA_BTBOOT_OK;
    }

    default:
        boot->ignored++;
        return AA_BTBOOT_OK;
    }
}

const char *aa_btboot_state_name(aa_btboot_state state)
{
    switch (state) {
    case AA_BTBOOT_IDLE:
        return "idle";
    case AA_BTBOOT_START_SENT:
        return "start_sent";
    case AA_BTBOOT_AWAIT_INFO:
        return "await_info";
    case AA_BTBOOT_INFO_SENT:
        return "info_sent";
    case AA_BTBOOT_CONNECTED:
        return "connected";
    case AA_BTBOOT_FAILED:
        return "failed";
    case AA_BTBOOT_VERSION_SENT:
        return "version_sent";
    }
    return "unknown";
}

const char *aa_btboot_status_name(aa_btboot_status status)
{
    switch (status) {
    case AA_BTBOOT_OK:
        return "ok";
    case AA_BTBOOT_ERR_ARGUMENT:
        return "argument";
    case AA_BTBOOT_ERR_STATE:
        return "state";
    case AA_BTBOOT_ERR_LENGTH:
        return "length";
    case AA_BTBOOT_ERR_BUFFER:
        return "buffer";
    case AA_BTBOOT_ERR_FIELD:
        return "field";
    case AA_BTBOOT_ERR_REFUSED:
        return "refused";
    }
    return "unknown";
}


/* Newer phone-side WPP 16.1+ codecs (IDs 4/5/11). They remain separate from
 * the explicit native WPP 4.1 flow above and the legacy default state machine. */
static bool modern_wpp_channels_valid(const uint32_t *channels, size_t count)
{
    if (count > AA_BTBOOT_MAX_CHANNELS || (channels == NULL && count != 0u))
        return false;
    for (size_t i = 0u; i < count; i++) {
        if (channels[i] > INT32_MAX)
            return false;
    }
    return true;
}

static aa_btboot_status modern_wpp_pack(uint16_t message_id, aa_proto_writer *writer,
                                        bool length_includes_message_id, uint8_t *out,
                                        size_t out_cap, size_t *out_len)
{
    if (!aa_proto_writer_ok(writer))
        return AA_BTBOOT_ERR_BUFFER;
    return aa_btboot_pack(message_id, writer->buf, aa_proto_writer_len(writer),
                          length_includes_message_id, out, out_cap, out_len);
}

aa_btboot_status aa_btboot_pack_version_request(const aa_btboot_version_request *request,
                                                bool length_includes_message_id, uint8_t *out,
                                                size_t out_cap, size_t *out_len)
{
    if (request == NULL || out == NULL || out_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *out_len = 0u;
    if (request->major_version == 0u || request->major_version > INT32_MAX ||
        request->minor_version > INT32_MAX || request->wifi_channel_preference > 3u ||
        !modern_wpp_channels_valid(request->supported_channels,
                                   request->supported_channels_count))
        return AA_BTBOOT_ERR_FIELD;

    uint8_t body[AA_BTBOOT_MAX_BODY];
    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, sizeof body);
    if (aa_proto_put_varint_field(&writer, 1u, request->major_version) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, request->minor_version) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 3u, request->wifi_channel_preference) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    for (size_t i = 0u; i < request->supported_channels_count; i++) {
        if (aa_proto_put_varint_field(&writer, 4u, request->supported_channels[i]) != AA_PROTO_OK)
            return AA_BTBOOT_ERR_BUFFER;
    }
    return modern_wpp_pack(AA_BTBOOT_MSG_VERSION_REQUEST, &writer,
                           length_includes_message_id, out, out_cap, out_len);
}

aa_btboot_status aa_btboot_unpack_version_response(const uint8_t *packet, size_t packet_len,
                                                   bool length_includes_message_id,
                                                   aa_btboot_version_response *response,
                                                   size_t *consumed)
{
    if (packet == NULL || response == NULL || consumed == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *consumed = 0u;
    memset(response, 0, sizeof *response);

    uint16_t message_id = 0u;
    const uint8_t *body = NULL;
    size_t body_len = 0u;
    size_t frame_len = 0u;
    const aa_btboot_status unpacked = aa_btboot_unpack(
        packet, packet_len, length_includes_message_id, &message_id, &body, &body_len, &frame_len);
    if (unpacked != AA_BTBOOT_OK)
        return unpacked;
    if (message_id != AA_BTBOOT_MSG_VERSION_RESPONSE)
        return AA_BTBOOT_ERR_REFUSED;

    aa_btboot_version_response parsed;
    memset(&parsed, 0, sizeof parsed);
    aa_proto_iter iter;
    aa_proto_iter_init(&iter, body, body_len);
    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        const aa_proto_status next = aa_proto_next(&iter, &field, &wire);
        if (next == AA_PROTO_END)
            break;
        if (next != AA_PROTO_OK)
            return AA_BTBOOT_ERR_FIELD;

        if (field == 3u) {
            size_t serial_len = 0u;
            if (wire != AA_PROTO_WIRE_LEN ||
                aa_proto_read_string(&iter, parsed.device_serial,
                                     sizeof parsed.device_serial, &serial_len) != AA_PROTO_OK)
                return AA_BTBOOT_ERR_FIELD;
            continue;
        }
        if (field == 1u || field == 2u || field == 4u || field == 5u) {
            uint64_t value = 0u;
            if (wire != AA_PROTO_WIRE_VARINT || aa_proto_read_varint(&iter, &value) != AA_PROTO_OK ||
                value > INT32_MAX)
                return AA_BTBOOT_ERR_FIELD;
            if (field == 1u) {
                parsed.major_version = (uint32_t)value;
                parsed.has_major_version = true;
            } else if (field == 2u) {
                parsed.minor_version = (uint32_t)value;
                parsed.has_minor_version = true;
            } else if (field == 4u) {
                parsed.version_status = (uint32_t)value;
                parsed.has_version_status = true;
            } else {
                parsed.selected_wifi_channel_type = (uint32_t)value;
                parsed.has_selected_channel_type = true;
            }
            continue;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return AA_BTBOOT_ERR_FIELD;
    }

    *response = parsed;
    *consumed = frame_len;
    return AA_BTBOOT_OK;
}

aa_btboot_status aa_btboot_pack_setup_info(const aa_btboot_setup_info *setup,
                                           bool length_includes_message_id, uint8_t *out,
                                           size_t out_cap, size_t *out_len)
{
    if (setup == NULL || out == NULL || out_len == NULL)
        return AA_BTBOOT_ERR_ARGUMENT;
    *out_len = 0u;
    if (setup->major_version == 0u || setup->major_version > INT32_MAX ||
        setup->minor_version > INT32_MAX || setup->setup_token_len == 0u ||
        setup->setup_token_len > AA_BTBOOT_MAX_SETUP_TOKEN ||
        !ip_text_usable(setup->ip) || setup->port == 0u || setup->port > 65535u ||
        validate_info(&setup->access_point) != AA_BTBOOT_OK ||
        !modern_wpp_channels_valid(setup->supported_channels,
                                   setup->supported_channels_count))
        return AA_BTBOOT_ERR_FIELD;

    uint8_t body[AA_BTBOOT_MAX_BODY];
    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, sizeof body);
    if (aa_proto_put_varint_field(&writer, 1u, setup->major_version) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, setup->minor_version) != AA_PROTO_OK ||
        aa_proto_put_len_field(&writer, 3u, setup->setup_token,
                               setup->setup_token_len) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;

    size_t endpoint_marker = 0u;
    if (aa_proto_begin_message(&writer, 4u, &endpoint_marker) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 1u, setup->ip) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 2u, setup->port) != AA_PROTO_OK ||
        aa_proto_end_message(&writer, endpoint_marker) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;

    size_t ap_marker = 0u;
    if (aa_proto_begin_message(&writer, 5u, &ap_marker) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 1u, setup->access_point.ssid) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 2u, setup->access_point.bssid) != AA_PROTO_OK ||
        aa_proto_put_string_field(&writer, 3u, setup->access_point.key) != AA_PROTO_OK ||
        aa_proto_put_varint_field(&writer, 4u, setup->access_point.security_mode) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;
    for (size_t i = 0u; i < setup->supported_channels_count; i++) {
        if (aa_proto_put_varint_field(&writer, 6u, setup->supported_channels[i]) != AA_PROTO_OK)
            return AA_BTBOOT_ERR_BUFFER;
    }
    if (aa_proto_end_message(&writer, ap_marker) != AA_PROTO_OK)
        return AA_BTBOOT_ERR_BUFFER;

    return modern_wpp_pack(AA_BTBOOT_MSG_SETUP_INFO, &writer,
                           length_includes_message_id, out, out_cap, out_len);
}
