/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Transport-free phone-role AA session. It wraps aa_mirror in AAP framing and a
 * caller-supplied TLS server provider so a future AOAP/USB adapter can carry the
 * car-facing leg without putting sockets or USB state in the protocol engine.
 */
#ifndef AA_MIRROR_SESSION_H
#define AA_MIRROR_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_mirror.h"
#include "aa_tls.h"
#include "aa_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_MIRROR_SESSION_QUEUE_DEPTH 8u
#define AA_MIRROR_SESSION_MAX_MESSAGE 4096u
#define AA_MIRROR_SESSION_MAX_FRAME \
    (AA_WIRE_HEADER_LEN + AA_WIRE_SIZE_EXTENDED_LEN + AA_MIRROR_SESSION_MAX_MESSAGE + 64u)

typedef enum {
    AA_MIRROR_SESSION_OK = 0,
    AA_MIRROR_SESSION_ERR_ARGUMENT = -1,
    AA_MIRROR_SESSION_ERR_STATE = -2,
    AA_MIRROR_SESSION_ERR_WIRE = -3,
    AA_MIRROR_SESSION_ERR_TLS = -4,
    AA_MIRROR_SESSION_ERR_MIRROR = -5,
    AA_MIRROR_SESSION_ERR_QUEUE = -6,
    AA_MIRROR_SESSION_ERR_PROTOCOL = -7
} aa_mirror_session_status;

typedef void (*aa_mirror_session_navigation_handler)(void *context, uint16_t message_id,
                                                     const uint8_t *body, size_t body_len);
/* Generic decrypted non-control channel callback. Return true to consume the
 * message (for example after forwarding it to the opposite bridge leg). */
typedef bool (*aa_mirror_session_message_handler)(void *context, uint8_t channel,
                                                  uint16_t message_id,
                                                  const uint8_t *body,
                                                  size_t body_len);

typedef struct {
    uint8_t data[AA_MIRROR_SESSION_MAX_FRAME];
    size_t len;
} aa_mirror_session_frame;

typedef struct {
    size_t consumed;
    aa_mirror_state state;
    aa_mirror_event event;
} aa_mirror_session_out;

typedef struct {
    const aa_tls_provider *provider;
    aa_mirror mirror;
    aa_tls tls;
    aa_wire_decode decode;
    aa_mirror_session_frame queue[AA_MIRROR_SESSION_QUEUE_DEPTH];
    size_t queue_head;
    size_t queue_count;
    uint8_t message[AA_MIRROR_SESSION_MAX_MESSAGE];
    uint8_t scratch[AA_MIRROR_SESSION_MAX_MESSAGE];
    uint8_t cipher[AA_MIRROR_SESSION_MAX_MESSAGE + 128u];
    aa_mirror_session_navigation_handler navigation_handler;
    void *navigation_context;
    aa_mirror_session_message_handler message_handler;
    void *message_context;
    bool failed;
} aa_mirror_session;

/* Fresh phone-role session; the HU speaks first, so start is implicit in feed. */
aa_mirror_session_status aa_mirror_session_reset(aa_mirror_session *session,
                                                 const aa_tls_provider *server_provider,
                                                 uint16_t major, uint16_t minor);

/* Observe decrypted car-originated NAVIGATION. The callback is synchronous and
 * must not retain body, which points into this session's scratch storage. */
void aa_mirror_session_set_navigation_handler(
    aa_mirror_session *session, aa_mirror_session_navigation_handler handler,
    void *context);
void aa_mirror_session_set_message_handler(
    aa_mirror_session *session, aa_mirror_session_message_handler handler,
    void *context);

/* Feed arbitrary transport bytes. Frames are reassembled; partial input is kept
 * in the decoder. Replies are queued as complete AAP frames. */
aa_mirror_session_status aa_mirror_session_feed(aa_mirror_session *session,
                                                const uint8_t *data, size_t len,
                                                aa_mirror_session_out *out);

/* Encrypt and queue an already-opened non-control channel message. SENSOR is
 * intentionally excluded; its EV data is provided by Battery locally. */
aa_mirror_session_status aa_mirror_session_send_channel_message(
    aa_mirror_session *session, uint8_t channel, uint16_t message_id,
    const uint8_t *body, size_t body_len);

bool aa_mirror_session_peek(const aa_mirror_session *session, const uint8_t **data,
                            size_t *len);
void aa_mirror_session_consume(aa_mirror_session *session);
size_t aa_mirror_session_pending(const aa_mirror_session *session);

const char *aa_mirror_session_status_name(aa_mirror_session_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_MIRROR_SESSION_H */
