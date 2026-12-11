/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_wpp_stream.h"

#include <string.h>

static uint16_t read_be16(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8) | (uint16_t)bytes[1]);
}

void aa_wpp_stream_reset(aa_wpp_stream *stream, bool length_includes_message_id)
{
    if (stream == NULL)
        return;
    memset(stream, 0, sizeof *stream);
    stream->length_includes_message_id = length_includes_message_id;
}

aa_wpp_stream_status aa_wpp_stream_feed(aa_wpp_stream *stream, const uint8_t *data, size_t len)
{
    if (stream == NULL || (data == NULL && len != 0u))
        return AA_WPP_STREAM_ERR_ARGUMENT;
    if (len > sizeof stream->bytes - stream->len)
        return AA_WPP_STREAM_ERR_BUFFER;
    if (len != 0u) {
        memcpy(stream->bytes + stream->len, data, len);
        stream->len += len;
    }
    return AA_WPP_STREAM_OK;
}

aa_wpp_stream_status aa_wpp_stream_next(aa_wpp_stream *stream, uint16_t *message_id,
                                        uint8_t *body, size_t body_cap, size_t *body_len)
{
    if (stream == NULL || message_id == NULL || body_len == NULL)
        return AA_WPP_STREAM_ERR_ARGUMENT;
    *body_len = 0u;
    if (stream->len < AA_BTBOOT_HEADER_LEN)
        return AA_WPP_STREAM_NEED_MORE;

    const uint16_t declared = read_be16(stream->bytes);
    size_t decoded_body_len = (size_t)declared;
    size_t packet_len = AA_BTBOOT_HEADER_LEN + decoded_body_len;
    if (stream->length_includes_message_id) {
        if (declared < 2u) {
            stream->len = 0u;
            stream->errors++;
            return AA_WPP_STREAM_ERR_LENGTH;
        }
        decoded_body_len = (size_t)declared - 2u;
        packet_len = 2u + (size_t)declared;
    }
    if (decoded_body_len > AA_BTBOOT_MAX_BODY || packet_len > AA_BTBOOT_MAX_PACKET) {
        stream->len = 0u;
        stream->errors++;
        return AA_WPP_STREAM_ERR_LENGTH;
    }
    if (stream->len < packet_len)
        return AA_WPP_STREAM_NEED_MORE;
    if (decoded_body_len > body_cap || (decoded_body_len != 0u && body == NULL))
        return AA_WPP_STREAM_ERR_BUFFER;

    *message_id = read_be16(stream->bytes + 2u);
    if (decoded_body_len != 0u)
        memcpy(body, stream->bytes + AA_BTBOOT_HEADER_LEN, decoded_body_len);
    *body_len = decoded_body_len;
    stream->len -= packet_len;
    if (stream->len != 0u)
        memmove(stream->bytes, stream->bytes + packet_len, stream->len);
    stream->packets++;
    return AA_WPP_STREAM_PACKET;
}

const char *aa_wpp_stream_status_name(aa_wpp_stream_status status)
{
    switch (status) {
    case AA_WPP_STREAM_OK: return "ok";
    case AA_WPP_STREAM_PACKET: return "packet";
    case AA_WPP_STREAM_NEED_MORE: return "need_more";
    case AA_WPP_STREAM_ERR_ARGUMENT: return "argument";
    case AA_WPP_STREAM_ERR_BUFFER: return "buffer";
    case AA_WPP_STREAM_ERR_LENGTH: return "length";
    }
    return "unknown";
}
