/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only integration test for the transport-neutral two-session bridge.
 * XOR TLS is deterministic test plumbing, not cryptography.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/aa_bridge_runtime.h"
#include "../src/aa_channels.h"
#include "../src/aa_cluster.h"
#include "../src/aa_control.h"
#include "../src/aa_mirror.h"
#include "../src/aa_nav.h"
#include "../src/aa_sensor.h"
#include "../src/aa_wire.h"

#define TEST_XOR 0x5Au
#define TEST_FRAME_CAP 8192u

typedef struct {
    uint8_t input[AA_SESSION_MAX_PAYLOAD];
    size_t input_len;
    uint8_t output[AA_SESSION_MAX_PAYLOAD];
    size_t output_len;
} fake_tls;

static unsigned g_failures;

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

static aa_tls_provider fake_provider(fake_tls *fake)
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

static bool make_encrypted_frame(uint8_t channel, uint16_t message_id,
                                 const uint8_t *body, size_t body_len,
                                 uint8_t *frame, size_t frame_cap, size_t *frame_len)
{
    uint8_t payload[AA_SESSION_MAX_PAYLOAD];
    if (body_len > sizeof payload - 2u || frame_len == NULL ||
        (body == NULL && body_len != 0u))
        return false;
    payload[0] = (uint8_t)(message_id >> 8);
    payload[1] = (uint8_t)message_id;
    if (body_len != 0u)
        memcpy(payload + 2u, body, body_len);
    for (size_t i = 0u; i < body_len + 2u; i++)
        payload[i] = (uint8_t)(payload[i] ^ TEST_XOR);
    return aa_wire_encode_message(channel, false, true, payload, body_len + 2u,
                                  AA_WIRE_MAX_FRAME_PAYLOAD, frame, frame_cap,
                                  frame_len) == AA_WIRE_OK;
}

static bool expect_decrypted(const uint8_t *frame, size_t frame_len, aa_tls *tls,
                             uint8_t wanted_channel, const uint8_t *expected,
                             size_t expected_len)
{
    aa_wire_decode decode;
    aa_wire_message message;
    uint8_t encoded[AA_SESSION_MAX_PAYLOAD];
    uint8_t plain[AA_SESSION_MAX_PAYLOAD];
    size_t consumed = 0u;
    size_t plain_len = 0u;

    aa_wire_decode_init(&decode);
    if (aa_wire_decode_message(&decode, frame, frame_len, encoded, sizeof encoded,
                               &message, &consumed) != AA_WIRE_OK || consumed != frame_len ||
        message.channel != wanted_channel || !message.encrypted ||
        aa_tls_decrypt(tls, message.payload, message.payload_len, plain, sizeof plain,
                       &plain_len) != AA_TLS_OK)
        return false;
    return plain_len == expected_len && memcmp(plain, expected, expected_len) == 0;
}

static void prepare_ready_sessions(aa_bridge_runtime *runtime,
                                   const aa_tls_provider *phone_provider,
                                   const aa_tls_provider *car_provider)
{
    const uint32_t mask = (1u << AA_CHANNEL_VIDEO) | (1u << AA_CHANNEL_MEDIA_AUDIO) |
                          (1u << AA_CHANNEL_NAVIGATION) | (1u << AA_CHANNEL_SENSOR);
    runtime->phone.control.state = AA_CONTROL_READY;
    runtime->phone.state = AA_SESSION_READY;
    runtime->phone.control.opened_mask = mask;
    runtime->phone.tls.provider = phone_provider;
    runtime->phone.tls.state = AA_TLS_ESTABLISHED_STATE;
    runtime->car.mirror.state = AA_MIRROR_READY;
    runtime->car.mirror.secure = true;
    runtime->car.mirror.opened_mask = mask;
    runtime->car.tls.provider = car_provider;
    runtime->car.tls.state = AA_TLS_ESTABLISHED_STATE;
}

static void test_runtime_pass_through_and_local_features(void)
{
    fake_tls phone_crypto;
    fake_tls car_crypto;
    memset(&phone_crypto, 0, sizeof phone_crypto);
    memset(&car_crypto, 0, sizeof car_crypto);
    aa_tls_provider phone_provider = fake_provider(&phone_crypto);
    aa_tls_provider car_provider = fake_provider(&car_crypto);
    aa_bridge_runtime runtime;
    aa_session_out phone_out;
    aa_mirror_session_out car_out;

    check("runtime init",
          aa_bridge_runtime_init(&runtime, &phone_provider, &car_provider, 1u, 0u) ==
              AA_BRIDGE_RUNTIME_OK);
    check("phone starts once",
          aa_bridge_runtime_start_phone(&runtime, &phone_out) == AA_BRIDGE_RUNTIME_OK &&
              phone_out.state == AA_SESSION_VERSION_SENT &&
              aa_bridge_runtime_phone_pending(&runtime) == 1u);
    aa_bridge_runtime_phone_consume(&runtime);
    check("phone start cannot repeat",
          aa_bridge_runtime_start_phone(&runtime, &phone_out) == AA_BRIDGE_RUNTIME_ERR_STATE);
    prepare_ready_sessions(&runtime, &phone_provider, &car_provider);

    /* Video/audio bytes are decrypted and re-encrypted by each independent leg,
     * while their AA channel and message payload remain unchanged. */
    static const uint8_t audio_body[] = {0xA1u, 0xB2u, 0xC3u};
    uint8_t frame[TEST_FRAME_CAP];
    size_t frame_len = 0u;
    const uint8_t expected_audio[] = {0x90u, 0x01u, 0xA1u, 0xB2u, 0xC3u};
    check("encode phone audio",
          make_encrypted_frame((uint8_t)AA_CHANNEL_MEDIA_AUDIO, 0x9001u,
                               audio_body, sizeof audio_body, frame, sizeof frame, &frame_len));
    check("feed phone audio",
          aa_bridge_runtime_feed_phone(&runtime, frame, frame_len, &phone_out) ==
              AA_BRIDGE_RUNTIME_OK);
    const uint8_t *queued = NULL;
    size_t queued_len = 0u;
    check("audio routed to car",
          aa_bridge_runtime_car_peek(&runtime, &queued, &queued_len) &&
              expect_decrypted(queued, queued_len, &runtime.car.tls,
                               (uint8_t)AA_CHANNEL_MEDIA_AUDIO,
                               expected_audio, sizeof expected_audio));
    aa_bridge_runtime_car_consume(&runtime);

    static const uint8_t video_body[] = {0x11u, 0x22u, 0x33u, 0x44u};
    const uint8_t expected_video[] = {0x90u, 0x02u, 0x11u, 0x22u, 0x33u, 0x44u};
    check("encode car video",
          make_encrypted_frame((uint8_t)AA_CHANNEL_VIDEO, 0x9002u,
                               video_body, sizeof video_body, frame, sizeof frame, &frame_len));
    check("feed car video",
          aa_bridge_runtime_feed_car(&runtime, frame, frame_len, &car_out) ==
              AA_BRIDGE_RUNTIME_OK);
    check("video routed to phone",
          aa_bridge_runtime_phone_peek(&runtime, &queued, &queued_len) &&
              expect_decrypted(queued, queued_len, &runtime.phone.tls,
                               (uint8_t)AA_CHANNEL_VIDEO,
                               expected_video, sizeof expected_video));
    aa_bridge_runtime_phone_consume(&runtime);

    /* The phone's NAVIGATION remains forwarded to the dongle and is also parsed
     * into a bounded cluster queue. */
    aa_nav_turn turn;
    uint8_t nav_body[128];
    size_t nav_len = 0u;
    memset(&turn, 0, sizeof turn);
    turn.has_road_name = true;
    (void)strcpy(turn.road_name, "Interstate 5 N");
    turn.has_maneuver = true;
    turn.maneuver = 8u;
    turn.has_side = true;
    turn.side = 2u;
    turn.has_distance = true;
    turn.distance_meters = 450;
    turn.has_unit = true;
    turn.unit = 1u;
    check("encode navigation event",
          aa_nav_encode_turn_event(&turn, nav_body, sizeof nav_body, &nav_len) == AA_NAV_OK);
    check("encode phone navigation",
          make_encrypted_frame((uint8_t)AA_CHANNEL_NAVIGATION, 0x8004u,
                               nav_body, nav_len, frame, sizeof frame, &frame_len));
    check("feed phone navigation",
          aa_bridge_runtime_feed_phone(&runtime, frame, frame_len, &phone_out) ==
              AA_BRIDGE_RUNTIME_OK);
    uint8_t expected_nav[AA_SESSION_MAX_PAYLOAD];
    expected_nav[0] = 0x80u;
    expected_nav[1] = 0x04u;
    memcpy(expected_nav + 2u, nav_body, nav_len);
    check("navigation forwarded to car",
          aa_bridge_runtime_car_peek(&runtime, &queued, &queued_len) &&
              expect_decrypted(queued, queued_len, &runtime.car.tls,
                               (uint8_t)AA_CHANNEL_NAVIGATION,
                               expected_nav, nav_len + 2u));
    aa_bridge_runtime_car_consume(&runtime);
    check("HUD outputs queued", aa_bridge_runtime_hud_pending(&runtime) == 3u);
    aa_bridge_output output;
    check("HUD turn output is measured CAN frame",
          aa_bridge_runtime_hud_peek(&runtime, &output) &&
              output.kind == AA_BRIDGE_OUTPUT_CAN_FRAME &&
              output.message_id == AA_CLUSTER_ID_TURN &&
              output.len == AA_CLUSTER_CAN_FRAME_LEN);
    aa_bridge_runtime_hud_consume(&runtime);
    check("HUD queue remains bounded", aa_bridge_runtime_hud_pending(&runtime) == 2u);
    while (aa_bridge_runtime_hud_pending(&runtime) != 0u)
        aa_bridge_runtime_hud_consume(&runtime);

    /* A phone SENSOR start request stays local; the Battery-owned EV model is
     * sent only after that request, never through the car-facing session. */
    runtime.phone.sensor.channel_open_answered = true;
    static const uint8_t sensor_start_body[] = {0x08u, 0x17u, 0x10u, 0xE8u, 0x07u};
    check("encode sensor start",
          make_encrypted_frame((uint8_t)AA_CHANNEL_SENSOR, 0x8001u,
                               sensor_start_body, sizeof sensor_start_body,
                               frame, sizeof frame, &frame_len));
    check("feed sensor start",
          aa_bridge_runtime_feed_phone(&runtime, frame, frame_len, &phone_out) ==
              AA_BRIDGE_RUNTIME_OK);
    check("sensor start handled locally",
          runtime.phone.sensor.ev_energy_requested && runtime.phone.sensor.started &&
              aa_bridge_runtime_car_pending(&runtime) == 0u);
    while (aa_bridge_runtime_phone_pending(&runtime) != 0u)
        aa_bridge_runtime_phone_consume(&runtime);

    aa_sensor_vehicle vehicle;
    memset(&vehicle, 0, sizeof vehicle);
    vehicle.valid = true;
    vehicle.soc_permille = 505u;
    vehicle.capacity_wh = 80000u;
    vehicle.range_m = 300000u;
    vehicle.max_charge_power_w = 150000;
    vehicle.max_discharge_power_w = 150000;
    vehicle.regen_capable = true;
    check("Battery snapshot accepted",
          aa_bridge_runtime_update_vehicle(&runtime, &vehicle) == AA_BRIDGE_RUNTIME_OK);
    uint8_t expected_sensor[AA_SENSOR_MAX_PAYLOAD];
    size_t expected_sensor_len = 0u;
    check("EV event expected vector",
          aa_sensor_encode_ev_energy(&vehicle, expected_sensor, sizeof expected_sensor,
                                     &expected_sensor_len) == AA_SENSOR_OK);
    check("EV SENSOR queued to phone only",
          aa_bridge_runtime_phone_peek(&runtime, &queued, &queued_len) &&
              expect_decrypted(queued, queued_len, &runtime.phone.tls,
                               (uint8_t)AA_CHANNEL_SENSOR,
                               expected_sensor, expected_sensor_len) &&
              aa_bridge_runtime_car_pending(&runtime) == 0u);
    aa_bridge_runtime_phone_consume(&runtime);

    aa_bridge_runtime_detach(&runtime);
    check("runtime detached", !runtime.initialized && !runtime.router.attached);
}

int main(void)
{
    test_runtime_pass_through_and_local_features();
    if (g_failures != 0u) {
        (void)fprintf(stderr, "aa_bridge_runtime: %u check(s) failed\n", g_failures);
        return 1;
    }
    (void)puts("aa_bridge_runtime: all checks passed");
    return 0;
}
