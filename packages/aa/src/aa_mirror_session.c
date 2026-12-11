/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Phone-role AA session wrapper. TLS records are carried in clear control
 * SSL_HANDSHAKE messages; after the server provider verifies the HU, aa_mirror
 * handles decrypted channel messages and its replies are encrypted before AAP
 * framing. This module has no sockets, USB calls, allocation or logging.
 */
#include "aa_mirror_session.h"

#include <string.h>

#include "aa_channels.h"

static uint16_t read_u16_be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_u16_be(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)(value & 0xFFu);
}

static aa_mirror_session_status fail(aa_mirror_session *session,
                                     aa_mirror_session_status status)
{
    session->failed = true;
    session->mirror.state = AA_MIRROR_FAILED;
    return status;
}

static aa_mirror_session_status queue_frame(aa_mirror_session *session, uint8_t channel,
                                            const uint8_t *payload, size_t payload_len,
                                            bool encrypted)
{
    if (session->queue_count >= AA_MIRROR_SESSION_QUEUE_DEPTH)
        return AA_MIRROR_SESSION_ERR_QUEUE;
    const size_t index = (session->queue_head + session->queue_count) %
                         AA_MIRROR_SESSION_QUEUE_DEPTH;
    aa_mirror_session_frame *frame = &session->queue[index];
    size_t frame_len = 0u;
    if (aa_wire_encode_message(channel, false, encrypted, payload, payload_len,
                               AA_WIRE_MAX_FRAME_PAYLOAD, frame->data,
                               sizeof frame->data, &frame_len) != AA_WIRE_OK)
        return AA_MIRROR_SESSION_ERR_QUEUE;
    frame->len = frame_len;
    session->queue_count++;
    return AA_MIRROR_SESSION_OK;
}

static aa_mirror_session_status queue_tls_handshake(aa_mirror_session *session,
                                                    const uint8_t *tls_data,
                                                    size_t tls_len)
{
    uint8_t payload[AA_TLS_MAX_HANDSHAKE_BLOB + 2u];
    if (tls_len > AA_TLS_MAX_HANDSHAKE_BLOB ||
        (tls_data == NULL && tls_len != 0u))
        return AA_MIRROR_SESSION_ERR_PROTOCOL;
    write_u16_be(payload, (uint16_t)AA_CONTROL_SSL_HANDSHAKE);
    if (tls_len != 0u)
        memcpy(payload + 2u, tls_data, tls_len);
    return queue_frame(session, (uint8_t)AA_CHANNEL_CONTROL, payload,
                       tls_len + 2u, false);
}

static aa_mirror_session_status start_tls_server(aa_mirror_session *session)
{
    size_t tls_len = 0u;
    const aa_tls_status status = aa_tls_begin(&session->tls, session->provider,
                                               session->cipher, sizeof session->cipher,
                                               &tls_len);
    if (status != AA_TLS_OK)
        return AA_MIRROR_SESSION_ERR_TLS;
    if (tls_len != 0u)
        return queue_tls_handshake(session, session->cipher, tls_len);
    return AA_MIRROR_SESSION_OK;
}

static aa_mirror_session_status queue_mirror_reply(aa_mirror_session *session,
                                                   const aa_mirror_out *reply)
{
    if (reply->payload_len == 0u)
        return AA_MIRROR_SESSION_OK;
    if (!reply->encrypted)
        return queue_frame(session, reply->channel, reply->payload,
                           reply->payload_len, false);

    size_t cipher_len = 0u;
    const aa_tls_status tls_status = aa_tls_encrypt(&session->tls, reply->payload,
                                                     reply->payload_len,
                                                     session->cipher,
                                                     sizeof session->cipher,
                                                     &cipher_len);
    if (tls_status != AA_TLS_OK)
        return AA_MIRROR_SESSION_ERR_TLS;
    return queue_frame(session, reply->channel, session->cipher, cipher_len, true);
}

static aa_mirror_session_status handle_server_handshake(aa_mirror_session *session,
                                                        const uint8_t *body,
                                                        size_t body_len,
                                                        aa_mirror_session_out *out)
{
    if (session->tls.state != AA_TLS_HANDSHAKING)
        return AA_MIRROR_SESSION_ERR_STATE;
    size_t tls_len = 0u;
    const aa_tls_status tls_status = aa_tls_on_handshake(&session->tls, body, body_len,
                                                         session->cipher,
                                                         sizeof session->cipher,
                                                         &tls_len);
    if (tls_status != AA_TLS_OK)
        return AA_MIRROR_SESSION_ERR_TLS;
    if (tls_len != 0u) {
        const aa_mirror_session_status queued =
            queue_tls_handshake(session, session->cipher, tls_len);
        if (queued != AA_MIRROR_SESSION_OK)
            return queued;
    }
    if (aa_tls_is_established(&session->tls))
        aa_mirror_set_secure(&session->mirror, true);
    out->state = session->mirror.state;
    return AA_MIRROR_SESSION_OK;
}

static aa_mirror_session_status handle_message(aa_mirror_session *session,
                                               const aa_wire_message *message,
                                               aa_mirror_session_out *out)
{
    const uint8_t *payload = message->payload;
    size_t payload_len = message->payload_len;
    bool decrypted = false;

    if (message->encrypted) {
        size_t plain_len = 0u;
        const aa_tls_status tls_status = aa_tls_decrypt(&session->tls,
                                                         message->payload,
                                                         message->payload_len,
                                                         session->scratch,
                                                         sizeof session->scratch,
                                                         &plain_len);
        if (tls_status != AA_TLS_OK)
            return AA_MIRROR_SESSION_ERR_TLS;
        payload = session->scratch;
        payload_len = plain_len;
        decrypted = true;
    }
    if (payload_len < 2u)
        return AA_MIRROR_SESSION_ERR_PROTOCOL;

    const uint16_t message_id = read_u16_be(payload);
    const uint8_t *body = payload + 2u;
    const size_t body_len = payload_len - 2u;

    if (message->channel == (uint8_t)AA_CHANNEL_CONTROL &&
        message_id == (uint16_t)AA_CONTROL_SSL_HANDSHAKE) {
        if (message->encrypted)
            return AA_MIRROR_SESSION_ERR_PROTOCOL;
        return handle_server_handshake(session, body, body_len, out);
    }

    /* The HU is a TLS client and speaks first after the clear version exchange.
     * Start the server before accepting the next (SSL_HANDSHAKE) control message. */
    if (!message->encrypted && message->channel == (uint8_t)AA_CHANNEL_CONTROL &&
        message_id != (uint16_t)AA_CONTROL_VERSION_REQUEST &&
        session->tls.state == AA_TLS_IDLE &&
        session->mirror.state != AA_MIRROR_IDLE)
        return AA_MIRROR_SESSION_ERR_STATE;

    if (message->channel != (uint8_t)AA_CHANNEL_CONTROL &&
        session->message_handler != NULL &&
        session->message_handler(session->message_context, message->channel,
                                 message_id, body, body_len)) {
        out->state = session->mirror.state;
        return AA_MIRROR_SESSION_OK;
    }

    if (message->channel == (uint8_t)AA_CHANNEL_NAVIGATION && decrypted &&
        session->navigation_handler != NULL)
        session->navigation_handler(session->navigation_context, message_id,
                                    body, body_len);

    aa_mirror_out reply;
    const aa_mirror_status mirror_status =
        aa_mirror_on_message(&session->mirror, message->channel, message_id,
                             body, body_len, &reply);
    if (mirror_status != AA_MIRROR_OK)
        return AA_MIRROR_SESSION_ERR_MIRROR;
    out->event = reply.event;
    out->state = reply.state;
    aa_mirror_session_status queued = queue_mirror_reply(session, &reply);
    if (queued != AA_MIRROR_SESSION_OK)
        return queued;

    if (!message->encrypted && message->channel == (uint8_t)AA_CHANNEL_CONTROL &&
        message_id == (uint16_t)AA_CONTROL_VERSION_REQUEST) {
        queued = start_tls_server(session);
        if (queued != AA_MIRROR_SESSION_OK)
            return queued;
    }
    return AA_MIRROR_SESSION_OK;
}

static aa_mirror_session_status handle_message_after_decode(aa_mirror_session *session,
                                                            const aa_wire_message *message,
                                                            aa_mirror_session_out *out)
{
    const aa_mirror_session_status status = handle_message(session, message, out);
    if (status != AA_MIRROR_SESSION_OK)
        return fail(session, status);
    return AA_MIRROR_SESSION_OK;
}

aa_mirror_session_status aa_mirror_session_reset(aa_mirror_session *session,
                                                 const aa_tls_provider *server_provider,
                                                 uint16_t major, uint16_t minor)
{
    if (session == NULL || server_provider == NULL)
        return AA_MIRROR_SESSION_ERR_ARGUMENT;
    memset(session, 0, sizeof *session);
    session->provider = server_provider;
    aa_mirror_reset(&session->mirror, major, minor);
    aa_tls_init(&session->tls);
    aa_wire_decode_init(&session->decode);
    return AA_MIRROR_SESSION_OK;
}

void aa_mirror_session_set_navigation_handler(
    aa_mirror_session *session, aa_mirror_session_navigation_handler handler,
    void *context)
{
    if (session == NULL)
        return;
    session->navigation_handler = handler;
    session->navigation_context = context;
}

void aa_mirror_session_set_message_handler(
    aa_mirror_session *session, aa_mirror_session_message_handler handler,
    void *context)
{
    if (session == NULL)
        return;
    session->message_handler = handler;
    session->message_context = context;
}

aa_mirror_session_status aa_mirror_session_send_channel_message(
    aa_mirror_session *session, uint8_t channel, uint16_t message_id,
    const uint8_t *body, size_t body_len)
{
    if (session == NULL || (body == NULL && body_len != 0u))
        return AA_MIRROR_SESSION_ERR_ARGUMENT;
    if (channel >= 32u || channel == (uint8_t)AA_CHANNEL_CONTROL ||
        channel == (uint8_t)AA_CHANNEL_SENSOR ||
        body_len > AA_MIRROR_SESSION_MAX_MESSAGE - 2u)
        return AA_MIRROR_SESSION_ERR_ARGUMENT;
    if (session->failed || session->mirror.state != AA_MIRROR_READY ||
        !session->mirror.secure || !aa_tls_is_established(&session->tls) ||
        (session->mirror.opened_mask & (1u << channel)) == 0u)
        return AA_MIRROR_SESSION_ERR_STATE;

    uint8_t payload[AA_MIRROR_SESSION_MAX_MESSAGE];
    write_u16_be(payload, message_id);
    if (body_len != 0u)
        memcpy(payload + 2u, body, body_len);
    size_t cipher_len = 0u;
    const aa_tls_status status = aa_tls_encrypt(&session->tls, payload, body_len + 2u,
                                                session->cipher, sizeof session->cipher,
                                                &cipher_len);
    if (status != AA_TLS_OK)
        return AA_MIRROR_SESSION_ERR_TLS;
    return queue_frame(session, channel, session->cipher, cipher_len, true);
}

aa_mirror_session_status aa_mirror_session_feed(aa_mirror_session *session,
                                                const uint8_t *data, size_t len,
                                                aa_mirror_session_out *out)
{
    if (session == NULL || out == NULL || (data == NULL && len != 0u))
        return AA_MIRROR_SESSION_ERR_ARGUMENT;
    if (session->failed)
        return AA_MIRROR_SESSION_ERR_STATE;
    out->consumed = 0u;
    out->state = session->mirror.state;
    out->event = AA_MIRROR_EVENT_NONE;

    while (out->consumed < len) {
        aa_wire_message message;
        size_t consumed = 0u;
        const aa_wire_status wire_status =
            aa_wire_decode_message(&session->decode, data + out->consumed,
                                   len - out->consumed, session->message,
                                   sizeof session->message, &message, &consumed);
        if (wire_status == AA_WIRE_END || wire_status == AA_WIRE_ERR_TRUNCATED) {
            out->consumed += consumed;
            break;
        }
        if (wire_status != AA_WIRE_OK) {
            out->state = AA_MIRROR_FAILED;
            return fail(session, AA_MIRROR_SESSION_ERR_WIRE);
        }
        out->consumed += consumed;
        const aa_mirror_session_status handled =
            handle_message_after_decode(session, &message, out);
        if (handled != AA_MIRROR_SESSION_OK) {
            out->state = AA_MIRROR_FAILED;
            return handled;
        }
    }
    out->state = session->mirror.state;
    return AA_MIRROR_SESSION_OK;
}

bool aa_mirror_session_peek(const aa_mirror_session *session, const uint8_t **data,
                            size_t *len)
{
    if (session == NULL || data == NULL || len == NULL || session->queue_count == 0u)
        return false;
    const aa_mirror_session_frame *frame = &session->queue[session->queue_head];
    *data = frame->data;
    *len = frame->len;
    return true;
}

void aa_mirror_session_consume(aa_mirror_session *session)
{
    if (session == NULL || session->queue_count == 0u)
        return;
    session->queue_head = (session->queue_head + 1u) % AA_MIRROR_SESSION_QUEUE_DEPTH;
    session->queue_count--;
}

size_t aa_mirror_session_pending(const aa_mirror_session *session)
{
    return session == NULL ? 0u : session->queue_count;
}

const char *aa_mirror_session_status_name(aa_mirror_session_status status)
{
    switch (status) {
    case AA_MIRROR_SESSION_OK:
        return "ok";
    case AA_MIRROR_SESSION_ERR_ARGUMENT:
        return "argument";
    case AA_MIRROR_SESSION_ERR_STATE:
        return "state";
    case AA_MIRROR_SESSION_ERR_WIRE:
        return "wire";
    case AA_MIRROR_SESSION_ERR_TLS:
        return "tls";
    case AA_MIRROR_SESSION_ERR_MIRROR:
        return "mirror";
    case AA_MIRROR_SESSION_ERR_QUEUE:
        return "queue";
    case AA_MIRROR_SESSION_ERR_PROTOCOL:
        return "protocol";
    }
    return "unknown";
}
