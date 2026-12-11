/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only phone-role mirror-session test. The fake TLS provider is a reversible
 * byte transform and is never deployed; real TLS client/server behavior is tested
 * separately against OpenSSL in aa_tls_openssl_test.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/aa_channels.h"
#include "../src/aa_mirror_session.h"
#include "../src/aa_proto.h"
#include "../src/aa_sensor.h"

#define TEST_FRAME_CAP 8192u
#define TEST_PAYLOAD_CAP 1024u
#define TEST_XOR 0x5Au

typedef struct {
    uint8_t pending[TEST_PAYLOAD_CAP];
    size_t pending_len;
    uint8_t incoming[TEST_PAYLOAD_CAP];
    size_t incoming_len;
    unsigned phase;
} fake_tls_server;

static unsigned g_failures;
static unsigned g_nav_calls;
static uint16_t g_nav_message_id;
static size_t g_nav_body_len;

static void check(const char *name, bool condition)
{
    if (!condition) {
        g_failures++;
        (void)fprintf(stderr, "FAIL %s\n", name);
    }
}

static aa_tls_status fake_reset(void *context)
{
    fake_tls_server *state = context;
    state->pending_len = 0u;
    state->incoming_len = 0u;
    state->phase = 0u;
    return AA_TLS_OK;
}

static aa_tls_status fake_handshake(void *context)
{
    fake_tls_server *state = context;
    if (state->phase == 0u) {
        state->phase = 1u; /* TLS server waits for the HU's ClientHello. */
        state->pending_len = 0u;
        return AA_TLS_OK;
    }
    if (state->phase == 1u && state->incoming_len == 9u &&
        memcmp(state->incoming, "HU_HELLO!", 9u) == 0) {
        memcpy(state->pending, "SERVER_DONE", 11u);
        state->pending_len = 11u;
        state->incoming_len = 0u;
        state->phase = 2u;
        return AA_TLS_ESTABLISHED;
    }
    if (state->phase >= 2u)
        return AA_TLS_ESTABLISHED;
    state->pending_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_status fake_feed(void *context, const uint8_t *data, size_t len)
{
    fake_tls_server *state = context;
    if (len > sizeof state->incoming)
        return AA_TLS_ERR_BUFFER;
    if (len != 0u)
        memcpy(state->incoming, data, len);
    state->incoming_len = len;
    return AA_TLS_OK;
}

static aa_tls_status fake_take(void *context, uint8_t *out, size_t out_cap,
                               size_t *out_len)
{
    fake_tls_server *state = context;
    if (out_len == NULL || (out == NULL && state->pending_len != 0u))
        return AA_TLS_ERR_ARGUMENT;
    if (state->pending_len > out_cap) {
        *out_len = 0u;
        return AA_TLS_ERR_BUFFER;
    }
    if (state->pending_len != 0u)
        memcpy(out, state->pending, state->pending_len);
    *out_len = state->pending_len;
    state->pending_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_status fake_write(void *context, const uint8_t *data, size_t len)
{
    fake_tls_server *state = context;
    if (len > sizeof state->pending)
        return AA_TLS_ERR_BUFFER;
    for (size_t i = 0u; i < len; i++)
        state->pending[i] = (uint8_t)(data[i] ^ TEST_XOR);
    state->pending_len = len;
    return AA_TLS_OK;
}

static aa_tls_status fake_read(void *context, uint8_t *out, size_t out_cap,
                               size_t *out_len)
{
    fake_tls_server *state = context;
    if (out == NULL || out_len == NULL)
        return AA_TLS_ERR_ARGUMENT;
    if (state->incoming_len > out_cap) {
        *out_len = 0u;
        return AA_TLS_ERR_BUFFER;
    }
    for (size_t i = 0u; i < state->incoming_len; i++)
        out[i] = (uint8_t)(state->incoming[i] ^ TEST_XOR);
    *out_len = state->incoming_len;
    state->incoming_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_provider fake_provider_vtable(fake_tls_server *state)
{
    aa_tls_provider provider;
    provider.context = state;
    provider.reset = fake_reset;
    provider.handshake = fake_handshake;
    provider.feed = fake_feed;
    provider.take = fake_take;
    provider.write = fake_write;
    provider.read = fake_read;
    return provider;
}

static bool encode_frame(uint8_t channel, bool encrypted, const uint8_t *payload,
                         size_t payload_len, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    return aa_wire_encode_message(channel, false, encrypted, payload, payload_len,
                                  64u, out, out_cap, out_len) == AA_WIRE_OK;
}

static aa_mirror_session_status feed_payload(aa_mirror_session *session, uint8_t channel,
                                             bool encrypted, const uint8_t *payload,
                                             size_t payload_len,
                                             aa_mirror_session_out *result)
{
    uint8_t frame[TEST_FRAME_CAP];
    uint8_t wire_payload[TEST_PAYLOAD_CAP];
    size_t frame_len = 0u;
    if (payload_len > sizeof wire_payload)
        return AA_MIRROR_SESSION_ERR_ARGUMENT;
    if (encrypted) {
        for (size_t i = 0u; i < payload_len; i++)
            wire_payload[i] = (uint8_t)(payload[i] ^ TEST_XOR);
        payload = wire_payload;
    }
    if (!encode_frame(channel, encrypted, payload, payload_len,
                      frame, sizeof frame, &frame_len))
        return AA_MIRROR_SESSION_ERR_WIRE;
    return aa_mirror_session_feed(session, frame, frame_len, result);
}

static bool take_message(aa_mirror_session *session, uint8_t *channel, bool *encrypted,
                         uint8_t *payload, size_t payload_cap, size_t *payload_len)
{
    const uint8_t *frame = NULL;
    size_t frame_len = 0u;
    if (!aa_mirror_session_peek(session, &frame, &frame_len))
        return false;
    aa_wire_decode decode;
    aa_wire_decode_init(&decode);
    aa_wire_message message;
    size_t consumed = 0u;
    const aa_wire_status status = aa_wire_decode_message(&decode, frame, frame_len,
                                                         payload, payload_cap,
                                                         &message, &consumed);
    if (status != AA_WIRE_OK || consumed != frame_len) {
        aa_mirror_session_consume(session);
        return false;
    }
    *channel = message.channel;
    *encrypted = message.encrypted;
    *payload_len = message.payload_len;
    if (message.encrypted) {
        for (size_t i = 0u; i < message.payload_len; i++)
            payload[i] = (uint8_t)(payload[i] ^ TEST_XOR);
    }
    aa_mirror_session_consume(session);
    return true;
}

static size_t discovery_body(uint8_t *body, size_t capacity)
{
    const uint8_t channels[] = {(uint8_t)AA_CHANNEL_SENSOR,
                                (uint8_t)AA_CHANNEL_NAVIGATION};
    aa_proto_writer writer;
    aa_proto_writer_init(&writer, body, capacity);
    for (size_t i = 0u; i < sizeof channels; i++) {
        size_t descriptor = 0u;
        size_t nested = 0u;
        if (aa_proto_begin_message(&writer, 1u, &descriptor) != AA_PROTO_OK ||
            aa_proto_put_varint_field(&writer, 1u, channels[i]) != AA_PROTO_OK ||
            aa_proto_begin_message(&writer, 2u, &nested) != AA_PROTO_OK ||
            aa_proto_end_message(&writer, nested) != AA_PROTO_OK ||
            aa_proto_end_message(&writer, descriptor) != AA_PROTO_OK)
            return 0u;
    }
    return aa_proto_writer_len(&writer);
}

static uint32_t channel_from_open(const uint8_t *payload, size_t payload_len)
{
    if (payload_len < 3u)
        return UINT32_MAX;
    aa_proto_iter iter;
    aa_proto_iter_init(&iter, payload + 2u, payload_len - 2u);
    for (;;) {
        uint32_t field = 0u;
        uint8_t wire = 0u;
        if (aa_proto_next(&iter, &field, &wire) != AA_PROTO_OK)
            return UINT32_MAX;
        if (field == 2u && wire == AA_PROTO_WIRE_VARINT) {
            uint64_t value = 0u;
            return aa_proto_read_varint(&iter, &value) == AA_PROTO_OK
                       ? (uint32_t)value : UINT32_MAX;
        }
        if (aa_proto_skip(&iter, wire) != AA_PROTO_OK)
            return UINT32_MAX;
    }
}

static void nav_handler(void *context, uint16_t message_id,
                        const uint8_t *body, size_t body_len)
{
    (void)context;
    g_nav_calls++;
    g_nav_message_id = message_id;
    g_nav_body_len = body_len;
    (void)body;
}

static void test_phone_role_flow(void)
{
    fake_tls_server fake;
    memset(&fake, 0, sizeof fake);
    aa_tls_provider provider = fake_provider_vtable(&fake);
    aa_mirror_session session;
    aa_mirror_session_out out;
    uint8_t payload[TEST_PAYLOAD_CAP];
    size_t payload_len = 0u;
    uint8_t channel = 0u;
    bool encrypted = false;

    g_nav_calls = 0u;
    g_nav_message_id = 0u;
    g_nav_body_len = 0u;
    check("mirror session reset",
          aa_mirror_session_reset(&session, &provider, 1u, 0u) == AA_MIRROR_SESSION_OK);
    aa_mirror_session_set_navigation_handler(&session, nav_handler, NULL);

    const uint8_t version_request[] = {0x00u, 0x01u, 0x00u, 0x01u, 0x00u, 0x00u};
    check("HU version request",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, false,
                       version_request, sizeof version_request, &out) == AA_MIRROR_SESSION_OK);
    check("version response frame",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("version response clear", channel == (uint8_t)AA_CHANNEL_CONTROL && !encrypted &&
                                         payload_len >= 2u && payload[1] == AA_CONTROL_VERSION_RESPONSE);
    check("server TLS handshaking", session.tls.state == AA_TLS_HANDSHAKING);

    uint8_t handshake[32] = {0x00u, (uint8_t)AA_CONTROL_SSL_HANDSHAKE};
    memcpy(handshake + 2u, "HU_HELLO!", 9u);
    check("HU TLS ClientHello",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, false,
                       handshake, 11u, &out) == AA_MIRROR_SESSION_OK);
    check("server TLS reply frame",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("server TLS reply clear", channel == (uint8_t)AA_CHANNEL_CONTROL && !encrypted &&
                                        payload_len == 13u && payload[1] == AA_CONTROL_SSL_HANDSHAKE &&
                                        memcmp(payload + 2u, "SERVER_DONE", 11u) == 0);
    check("server TLS established", aa_tls_is_established(&session.tls) && session.mirror.secure);

    const uint8_t auth_complete[] = {0x00u, (uint8_t)AA_CONTROL_AUTH_COMPLETE, 0x08u, 0x00u};
    check("HU auth complete",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, false,
                       auth_complete, sizeof auth_complete, &out) == AA_MIRROR_SESSION_OK);
    check("encrypted discovery request",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("discovery request shape", channel == (uint8_t)AA_CHANNEL_CONTROL && encrypted &&
                                          payload_len > 2u && payload[1] == AA_CONTROL_SERVICE_DISCOVERY_REQUEST);

    uint8_t discover[128];
    const size_t discover_len = discovery_body(discover, sizeof discover);
    uint8_t control[160] = {0x00u, (uint8_t)AA_CONTROL_SERVICE_DISCOVERY_RESPONSE};
    memcpy(control + 2u, discover, discover_len);
    check("discovery response",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, true,
                       control, discover_len + 2u, &out) == AA_MIRROR_SESSION_OK);
    check("sensor open request",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("sensor open channel", channel == (uint8_t)AA_CHANNEL_CONTROL && encrypted &&
                                       payload_len >= 2u && payload[1] == AA_CONTROL_CHANNEL_OPEN_REQUEST &&
                                       channel_from_open(payload, payload_len) == (uint32_t)AA_CHANNEL_SENSOR);

    const uint8_t open_ok[] = {0x00u, (uint8_t)AA_CONTROL_CHANNEL_OPEN_RESPONSE, 0x08u, 0x00u};
    check("sensor open accepted",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, true,
                       open_ok, sizeof open_ok, &out) == AA_MIRROR_SESSION_OK);
    check("navigation open request",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("navigation channel requested", channel_from_open(payload, payload_len) ==
                                                (uint32_t)AA_CHANNEL_NAVIGATION);
    check("navigation open accepted",
          feed_payload(&session, (uint8_t)AA_CHANNEL_CONTROL, true,
                       open_ok, sizeof open_ok, &out) == AA_MIRROR_SESSION_OK);
    check("EV sensor start request",
          take_message(&session, &channel, &encrypted, payload, sizeof payload, &payload_len));
    check("EV start request shape", channel == (uint8_t)AA_CHANNEL_SENSOR && encrypted &&
                                         payload_len >= 2u && payload[0] == 0x80u && payload[1] == 0x01u);

    aa_sensor_vehicle vehicle;
    memset(&vehicle, 0, sizeof vehicle);
    vehicle.valid = true;
    vehicle.soc_permille = 500u;
    vehicle.capacity_wh = 80000u;
    vehicle.max_charge_power_w = -1;
    vehicle.max_discharge_power_w = -1;
    uint8_t ev[AA_SENSOR_MAX_PAYLOAD];
    size_t ev_len = 0u;
    check("EV test vector",
          aa_sensor_encode_ev_energy(&vehicle, ev, sizeof ev, &ev_len) == AA_SENSOR_OK);
    check("HU EV event accepted",
          feed_payload(&session, (uint8_t)AA_CHANNEL_SENSOR, true,
                       ev, ev_len, &out) == AA_MIRROR_SESSION_OK);
    check("mirror records EV", session.mirror.ev_seen &&
                                    session.mirror.ev_capacity_wh == 80000);
    check("EV event surfaced", out.event == AA_MIRROR_EVENT_EV_MODEL);

    const uint8_t nav[] = {0x00u, 0x01u, 0x02u, 0x03u};
    uint8_t nav_payload[8] = {0x80u, 0x04u};
    memcpy(nav_payload + 2u, nav, sizeof nav);
    check("HU NAVIGATION received",
          feed_payload(&session, (uint8_t)AA_CHANNEL_NAVIGATION, true,
                       nav_payload, sizeof nav + 2u, &out) == AA_MIRROR_SESSION_OK);
    check("navigation observer call count", g_nav_calls == 1u);
    check("navigation observer message id", g_nav_message_id == 0x8004u);
    check("navigation observer body length", g_nav_body_len == sizeof nav);
    check("mirror remains ready", session.mirror.state == AA_MIRROR_READY);
}

int main(void)
{
    test_phone_role_flow();
    if (g_failures != 0u)
        return 1;
    (void)puts("aa_mirror_session: all checks passed");
    return 0;
}
