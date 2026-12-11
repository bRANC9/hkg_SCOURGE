/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only test for message-level routing between the two AA session roles.
 * The XOR provider is deterministic test plumbing, not cryptography.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../src/aa_bridge_router.h"
#include "../src/aa_sensor.h"

#define TEST_FRAME_CAP 8192u
#define TEST_XOR 0x5Au

typedef struct {
    uint8_t input[AA_SESSION_MAX_PAYLOAD];
    size_t input_len;
    uint8_t output[AA_SESSION_MAX_PAYLOAD];
    size_t output_len;
} fake_tls;

static unsigned g_failures;
static unsigned g_phone_nav_events;
static unsigned g_car_nav_events;

static void check(const char *name, bool condition)
{
    if (!condition) {
        g_failures++;
        (void)fprintf(stderr, "FAIL %s\n", name);
    }
}

static aa_tls_status fake_reset(void *context)
{
    fake_tls *fake = context;
    fake->input_len = 0u;
    fake->output_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_status fake_handshake(void *context)
{
    (void)context;
    return AA_TLS_ESTABLISHED;
}

static aa_tls_status fake_feed(void *context, const uint8_t *data, size_t len)
{
    fake_tls *fake = context;
    if (len > sizeof fake->input)
        return AA_TLS_ERR_BUFFER;
    if (len != 0u)
        memcpy(fake->input, data, len);
    fake->input_len = len;
    return AA_TLS_OK;
}

static aa_tls_status fake_take(void *context, uint8_t *out, size_t cap, size_t *out_len)
{
    fake_tls *fake = context;
    if (out_len == NULL)
        return AA_TLS_ERR_ARGUMENT;
    if (fake->output_len > cap) {
        *out_len = 0u;
        return AA_TLS_ERR_BUFFER;
    }
    if (fake->output_len != 0u)
        memcpy(out, fake->output, fake->output_len);
    *out_len = fake->output_len;
    fake->output_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_status fake_write(void *context, const uint8_t *data, size_t len)
{
    fake_tls *fake = context;
    if (len > sizeof fake->output)
        return AA_TLS_ERR_BUFFER;
    for (size_t i = 0u; i < len; i++)
        fake->output[i] = (uint8_t)(data[i] ^ TEST_XOR);
    fake->output_len = len;
    return AA_TLS_OK;
}

static aa_tls_status fake_read(void *context, uint8_t *out, size_t cap, size_t *out_len)
{
    fake_tls *fake = context;
    if (out == NULL || out_len == NULL)
        return AA_TLS_ERR_ARGUMENT;
    if (fake->input_len > cap) {
        *out_len = 0u;
        return AA_TLS_ERR_BUFFER;
    }
    for (size_t i = 0u; i < fake->input_len; i++)
        out[i] = (uint8_t)(fake->input[i] ^ TEST_XOR);
    *out_len = fake->input_len;
    fake->input_len = 0u;
    return AA_TLS_OK;
}

static aa_tls_provider fake_vtable(fake_tls *fake)
{
    aa_tls_provider provider;
    provider.context = fake;
    provider.reset = fake_reset;
    provider.handshake = fake_handshake;
    provider.feed = fake_feed;
    provider.take = fake_take;
    provider.write = fake_write;
    provider.read = fake_read;
    return provider;
}

static void nav_phone_observer(void *context, uint16_t message_id,
                               const uint8_t *body, size_t body_len)
{
    (void)context;
    (void)body;
    (void)body_len;
    if (message_id == 0x8004u)
        g_phone_nav_events++;
}

static void nav_car_observer(void *context, uint16_t message_id,
                             const uint8_t *body, size_t body_len)
{
    (void)context;
    (void)body;
    (void)body_len;
    if (message_id == 0x8004u)
        g_car_nav_events++;
}

static bool make_encrypted_frame(uint8_t channel, uint16_t message_id,
                                 const uint8_t *body, size_t body_len,
                                 uint8_t *frame, size_t frame_cap, size_t *frame_len)
{
    uint8_t payload[AA_SESSION_MAX_PAYLOAD];
    if (body_len > sizeof payload - 2u)
        return false;
    payload[0] = (uint8_t)(message_id >> 8);
    payload[1] = (uint8_t)message_id;
    if (body_len != 0u)
        memcpy(payload + 2u, body, body_len);
    for (size_t i = 0u; i < body_len + 2u; i++)
        payload[i] = (uint8_t)(payload[i] ^ TEST_XOR);
    return aa_wire_encode_message(channel, false, true, payload, body_len + 2u,
                                  128u, frame, frame_cap, frame_len) == AA_WIRE_OK;
}

static bool take_decrypted_frame(aa_tls *tls, bool (*peek)(const void *, const uint8_t **, size_t *),
                                 void *session, void (*consume)(void *), uint8_t wanted_channel,
                                 const uint8_t *expected, size_t expected_len)
{
    const uint8_t *frame = NULL;
    size_t frame_len = 0u;
    if (!peek(session, &frame, &frame_len))
        return false;
    aa_wire_decode decode;
    aa_wire_decode_init(&decode);
    aa_wire_message message;
    uint8_t payload[AA_SESSION_MAX_PAYLOAD];
    size_t consumed = 0u;
    if (aa_wire_decode_message(&decode, frame, frame_len, payload, sizeof payload,
                               &message, &consumed) != AA_WIRE_OK || consumed != frame_len ||
        message.channel != wanted_channel || !message.encrypted) {
        consume(session);
        return false;
    }
    size_t plain_len = 0u;
    const aa_tls_status tls_status = aa_tls_decrypt(tls, message.payload, message.payload_len,
                                                    payload, sizeof payload, &plain_len);
    consume(session);
    return tls_status == AA_TLS_OK && plain_len == expected_len &&
           memcmp(payload, expected, expected_len) == 0;
}

static bool phone_peek(const void *opaque, const uint8_t **data, size_t *len)
{
    return aa_session_peek(opaque, data, len);
}

static void phone_consume(void *opaque)
{
    aa_session_consume(opaque);
}

static bool car_peek(const void *opaque, const uint8_t **data, size_t *len)
{
    return aa_mirror_session_peek(opaque, data, len);
}

static void car_consume(void *opaque)
{
    aa_mirror_session_consume(opaque);
}

static void test_channel_router(void)
{
    fake_tls phone_crypto;
    fake_tls car_crypto;
    memset(&phone_crypto, 0, sizeof phone_crypto);
    memset(&car_crypto, 0, sizeof car_crypto);
    aa_tls_provider phone_provider = fake_vtable(&phone_crypto);
    aa_tls_provider car_provider = fake_vtable(&car_crypto);
    aa_session phone;
    aa_mirror_session car;
    aa_bridge_router router;

    check("phone session reset", aa_session_reset(&phone, &phone_provider, 1u, 0u) == AA_SESSION_OK);
    check("car mirror reset", aa_mirror_session_reset(&car, &car_provider, 1u, 0u) ==
                                  AA_MIRROR_SESSION_OK);
    phone.control.state = AA_CONTROL_READY;
    phone.state = AA_SESSION_READY;
    phone.control.opened_mask = (1u << AA_CHANNEL_VIDEO) | (1u << AA_CHANNEL_MEDIA_AUDIO) |
                                 (1u << AA_CHANNEL_NAVIGATION);
    phone.tls.provider = &phone_provider;
    phone.tls.state = AA_TLS_ESTABLISHED_STATE;
    car.mirror.state = AA_MIRROR_READY;
    car.mirror.secure = true;
    car.mirror.opened_mask = phone.control.opened_mask;
    car.tls.provider = &car_provider;
    car.tls.state = AA_TLS_ESTABLISHED_STATE;

    g_phone_nav_events = 0u;
    g_car_nav_events = 0u;
    aa_session_set_navigation_handler(&phone, nav_phone_observer, NULL);
    aa_mirror_session_set_navigation_handler(&car, nav_car_observer, NULL);
    check("router attach", aa_bridge_router_attach(&router, &phone, &car) ==
                               AA_BRIDGE_ROUTER_OK);

    static const uint8_t audio_body[] = {0xA1u, 0xB2u, 0xC3u};
    uint8_t frame[TEST_FRAME_CAP];
    size_t frame_len = 0u;
    aa_session_out phone_out;
    check("phone audio frame encode",
          make_encrypted_frame((uint8_t)AA_CHANNEL_MEDIA_AUDIO, 0x9001u,
                               audio_body, sizeof audio_body, frame, sizeof frame, &frame_len));
    check("phone-to-car audio feed",
          aa_session_feed(&phone, frame, frame_len, &phone_out) == AA_SESSION_OK);
    check("phone-to-car count", router.phone_to_car_messages == 1u);
    const uint8_t phone_audio_message[] = {0x90u, 0x01u, 0xA1u, 0xB2u, 0xC3u};
    check("car receives encrypted phone audio",
          take_decrypted_frame(&car.tls, car_peek, &car, car_consume,
                               (uint8_t)AA_CHANNEL_MEDIA_AUDIO,
                               phone_audio_message, sizeof phone_audio_message));

    static const uint8_t video_body[] = {0x11u, 0x22u, 0x33u, 0x44u};
    aa_mirror_session_out car_out;
    check("car video frame encode",
          make_encrypted_frame((uint8_t)AA_CHANNEL_VIDEO, 0x9002u,
                               video_body, sizeof video_body, frame, sizeof frame, &frame_len));
    check("car-to-phone video feed",
          aa_mirror_session_feed(&car, frame, frame_len, &car_out) == AA_MIRROR_SESSION_OK);
    check("car-to-phone count", router.car_to_phone_messages == 1u);
    const uint8_t car_video_message[] = {0x90u, 0x02u, 0x11u, 0x22u, 0x33u, 0x44u};
    check("phone receives encrypted car video",
          take_decrypted_frame(&phone.tls, phone_peek, &phone, phone_consume,
                               (uint8_t)AA_CHANNEL_VIDEO,
                               car_video_message, sizeof car_video_message));

    static const uint8_t nav_body[] = {0x01u, 0x02u};
    check("phone nav frame encode",
          make_encrypted_frame((uint8_t)AA_CHANNEL_NAVIGATION, 0x8004u,
                               nav_body, sizeof nav_body, frame, sizeof frame, &frame_len));
    check("phone nav feed",
          aa_session_feed(&phone, frame, frame_len, &phone_out) == AA_SESSION_OK);
    check("phone nav forwarded and observed", router.phone_to_car_messages == 2u &&
                                                     g_phone_nav_events == 1u);
    const uint8_t nav_message[] = {0x80u, 0x04u, 0x01u, 0x02u};
    check("car receives phone navigation",
          take_decrypted_frame(&car.tls, car_peek, &car, car_consume,
                               (uint8_t)AA_CHANNEL_NAVIGATION,
                               nav_message, sizeof nav_message));

    check("car nav frame encode",
          make_encrypted_frame((uint8_t)AA_CHANNEL_NAVIGATION, 0x8004u,
                               nav_body, sizeof nav_body, frame, sizeof frame, &frame_len));
    check("car nav feed",
          aa_mirror_session_feed(&car, frame, frame_len, &car_out) == AA_MIRROR_SESSION_OK);
    check("car nav forwarded and observed", router.car_to_phone_messages == 2u &&
                                                   g_car_nav_events == 1u);
    check("phone receives car navigation",
          take_decrypted_frame(&phone.tls, phone_peek, &phone, phone_consume,
                               (uint8_t)AA_CHANNEL_NAVIGATION,
                               nav_message, sizeof nav_message));

    /* A phone SENSOR start request is handled locally by aa_session and never
     * reaches the car-facing router callback. */
    phone.sensor.channel_open_answered = true;
    const uint8_t sensor_start[] = {0x80u, 0x01u, 0x08u, 0x17u, 0x10u, 0xE8u, 0x07u};
    check("phone sensor start handled locally",
          make_encrypted_frame((uint8_t)AA_CHANNEL_SENSOR, 0x8001u,
                               sensor_start + 2u, sizeof sensor_start - 2u,
                               frame, sizeof frame, &frame_len) &&
              aa_session_feed(&phone, frame, frame_len, &phone_out) == AA_SESSION_OK);
    check("phone sensor stays local", phone.sensor.ev_energy_requested &&
                                          router.phone_to_car_messages == 2u);
    check("phone sensor reply queued", aa_session_pending(&phone) == 1u);
    aa_session_consume(&phone);

    /* The car side reports an EV event to the mirror for diagnostics, but it is
     * not forwarded to the phone: the Battery-owned model is the bridge source. */
    aa_sensor_vehicle car_vehicle;
    memset(&car_vehicle, 0, sizeof car_vehicle);
    car_vehicle.valid = true;
    car_vehicle.soc_permille = 500u;
    car_vehicle.capacity_wh = 80000u;
    car_vehicle.max_charge_power_w = -1;
    car_vehicle.max_discharge_power_w = -1;
    uint8_t car_ev[AA_SENSOR_MAX_PAYLOAD];
    size_t car_ev_len = 0u;
    check("car EV vector", aa_sensor_encode_ev_energy(&car_vehicle, car_ev,
                                                       sizeof car_ev, &car_ev_len) == AA_SENSOR_OK);
    check("car EV frame encode",
          car_ev_len >= 2u &&
              make_encrypted_frame((uint8_t)AA_CHANNEL_SENSOR, 0x8003u,
                                   car_ev + 2u, car_ev_len - 2u,
                                   frame, sizeof frame, &frame_len));
    check("car EV handled locally",
          aa_mirror_session_feed(&car, frame, frame_len, &car_out) == AA_MIRROR_SESSION_OK &&
              car.mirror.ev_seen);
    check("car EV not forwarded", router.sensor_local_messages == 1u &&
                                       router.car_to_phone_messages == 2u &&
                                       aa_session_pending(&phone) == 0u);

    check("sensor cannot be sent through phone session",
          aa_session_send_channel_message(&phone, (uint8_t)AA_CHANNEL_SENSOR,
                                          0x8003u, nav_body, sizeof nav_body) ==
              AA_SESSION_ERR_ARGUMENT);
    check("sensor cannot be sent through car session",
          aa_mirror_session_send_channel_message(&car, (uint8_t)AA_CHANNEL_SENSOR,
                                                 0x8003u, nav_body, sizeof nav_body) ==
              AA_MIRROR_SESSION_ERR_ARGUMENT);
    check("unopened phone channel refused",
          aa_session_send_channel_message(&phone, (uint8_t)AA_CHANNEL_SPEECH_AUDIO,
                                          0x9003u, nav_body, sizeof nav_body) ==
              AA_SESSION_ERR_STATE);
    check("unopened car channel refused",
          aa_mirror_session_send_channel_message(&car, (uint8_t)AA_CHANNEL_SPEECH_AUDIO,
                                                 0x9003u, nav_body, sizeof nav_body) ==
              AA_MIRROR_SESSION_ERR_STATE);
    check("sensor remains local", router.sensor_local_messages == 1u);
    check("route error count", router.rejected_routes == 0u);
    aa_bridge_router_detach(&router);
}

int main(void)
{
    test_channel_router();
    if (g_failures != 0u)
        return 1;
    (void)puts("aa_bridge_router: all checks passed");
    return 0;
}
