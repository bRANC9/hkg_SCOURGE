/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "../transport/aa_vbtd_spp_bootstrap.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define TX_CAPTURE_CAP 8u

typedef struct {
    size_t count;
    uint8_t frames[TX_CAPTURE_CAP][AA_VBTD_SPP_TX_FRAME_SIZE];
} tx_capture;

static unsigned failures;

static void check(const char *name, bool condition)
{
    if (!condition) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static int capture_tx(void *context,
                      const uint8_t frame[AA_VBTD_SPP_BOOTSTRAP_TX_CAP])
{
    tx_capture *capture = context;
    if (capture == NULL || capture->count >= TX_CAPTURE_CAP)
        return -1;
    memcpy(capture->frames[capture->count++], frame,
           AA_VBTD_SPP_BOOTSTRAP_TX_CAP);
    return 0;
}

static bool frame_message_id(const tx_capture *capture, size_t index,
                             uint16_t *message_id)
{
    if (capture == NULL || message_id == NULL || index >= capture->count)
        return false;
    const uint8_t *frame = capture->frames[index];
    const size_t payload_len = (size_t)frame[2] | ((size_t)frame[3] << 8);
    if (payload_len == 0u || payload_len > AA_VBTD_SPP_MAX_PAYLOAD)
        return false;
    const uint8_t *body = NULL;
    size_t body_len = 0u;
    size_t consumed = 0u;
    return aa_btboot_unpack(frame + 4u, payload_len, false, message_id,
                            &body, &body_len, &consumed) == AA_BTBOOT_OK &&
           consumed == payload_len;
}

static int send_wpp_record(aa_vbtd_spp_bootstrap *bootstrap, uint16_t channel,
                           uint16_t message_id, const uint8_t *body,
                           size_t body_len)
{
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    if (aa_btboot_pack(message_id, body, body_len, false, packet,
                       sizeof packet, &packet_len) != AA_BTBOOT_OK)
        return -1;
    return aa_vbtd_spp_bootstrap_on_record(bootstrap, AA_VBTD_SPP_EVENT_DATA,
                                           0u, channel, packet, packet_len);
}

static void test_vbtd_spp_wpp41_session(void)
{
    aa_vbtd_spp_bootstrap bootstrap;
    aa_btboot_start start;
    aa_btboot_info info;
    tx_capture tx = {0};
    uint16_t message_id = 0u;

    memset(&start, 0, sizeof start);
    strcpy(start.ip, "10.42.0.1");
    start.port = 5277u;
    memset(&info, 0, sizeof info);
    strcpy(info.ssid, "SCOURGE-AA");
    strcpy(info.key, "testpass123");
    strcpy(info.bssid, "DC:A6:32:E7:5A:FE");
    info.security_mode = AA_BTBOOT_SECURITY_WPA2_PERSONAL;
    info.ap_type = AA_BTBOOT_AP_STATIC;

    check("bootstrap init", aa_vbtd_spp_bootstrap_init(
              &bootstrap, &start, &info, 5180u, 0, capture_tx, &tx) ==
              AA_VBTD_SPP_BOOTSTRAP_OK);
    check("SPP open emits version request", aa_vbtd_spp_bootstrap_on_record(
              &bootstrap, AA_VBTD_SPP_EVENT_OPEN, 0u, 3u, NULL, 0u) == 0 &&
              tx.count == 1u && frame_message_id(&tx, 0u, &message_id) &&
              message_id == AA_BTBOOT_MSG_VERSION_REQUEST &&
              tx.frames[0][0] == 3u && tx.frames[0][1] == 0u);
      check("open diagnostics identify version request",
            bootstrap.records_received == 1u &&
            bootstrap.last_event == AA_VBTD_SPP_EVENT_OPEN &&
            bootstrap.last_channel == 3u &&
            bootstrap.last_tx_message_id == AA_BTBOOT_MSG_VERSION_REQUEST &&
            bootstrap.last_result == 0 &&
            bootstrap.boot.state == AA_BTBOOT_VERSION_SENT);

    const uint8_t version_response_body[] = {
        0x08u, 0x04u, 0x10u, 0x01u, 0x20u, 0x00u
    };
    uint8_t version_packet[AA_BTBOOT_MAX_PACKET];
    size_t version_packet_len = 0u;
    check("pack fake version response", aa_btboot_pack(
              AA_BTBOOT_MSG_VERSION_RESPONSE, version_response_body,
              sizeof version_response_body, false, version_packet,
              sizeof version_packet, &version_packet_len) == AA_BTBOOT_OK);
    check("first fragmented WPP read", aa_vbtd_spp_bootstrap_on_record(
              &bootstrap, AA_VBTD_SPP_EVENT_DATA, 0u, 3u,
              version_packet, 3u) == 0 && tx.count == 1u);
      check("fragment diagnostics show incomplete response",
            bootstrap.records_received == 2u &&
            bootstrap.last_event == AA_VBTD_SPP_EVENT_DATA &&
            bootstrap.last_payload_len == 3u &&
            bootstrap.wpp_packets_received == 0u &&
            bootstrap.last_rx_message_id == 0u &&
            bootstrap.tx_frames_sent == 1u);
    check("complete version response emits start request",
          aa_vbtd_spp_bootstrap_on_record(
              &bootstrap, AA_VBTD_SPP_EVENT_DATA, 0u, 3u,
              version_packet + 3u, version_packet_len - 3u) == 0 &&
          tx.count == 2u && frame_message_id(&tx, 1u, &message_id) &&
          message_id == AA_BTBOOT_MSG_START_REQUEST &&
          bootstrap.boot.state == AA_BTBOOT_START_SENT &&
          bootstrap.wpp_packets_received == 1u &&
          bootstrap.last_rx_message_id == AA_BTBOOT_MSG_VERSION_RESPONSE &&
          bootstrap.last_tx_message_id == AA_BTBOOT_MSG_START_REQUEST &&
          bootstrap.tx_frames_sent == 2u);

    const uint8_t start_response[] = {0x18u, 0x00u};
    check("phone accepts start request", send_wpp_record(
              &bootstrap, 3u, AA_BTBOOT_MSG_START_RESPONSE,
              start_response, sizeof start_response) == 0 &&
              bootstrap.boot.state == AA_BTBOOT_AWAIT_INFO && tx.count == 2u &&
              bootstrap.wpp_packets_received == 2u &&
              bootstrap.last_rx_message_id == AA_BTBOOT_MSG_START_RESPONSE);
    check("info request emits AP response", send_wpp_record(
              &bootstrap, 3u, AA_BTBOOT_MSG_INFO_REQUEST, NULL, 0u) == 0 &&
              tx.count == 3u && frame_message_id(&tx, 2u, &message_id) &&
              message_id == AA_BTBOOT_MSG_INFO_RESPONSE &&
              bootstrap.wpp_packets_received == 3u &&
              bootstrap.last_rx_message_id == AA_BTBOOT_MSG_INFO_REQUEST &&
              bootstrap.last_tx_message_id == AA_BTBOOT_MSG_INFO_RESPONSE &&
              tx.frames[2][4u + 4u + 2u + 12u + 13u + 19u] == 0x28u &&
              tx.frames[2][4u + 4u + 2u + 12u + 13u + 19u + 1u] == 0u &&
              bootstrap.boot.state == AA_BTBOOT_INFO_SENT);

    const uint8_t connect_status[] = {0x08u, 0x00u};
    check("phone completes bootstrap", send_wpp_record(
              &bootstrap, 3u, AA_BTBOOT_MSG_CONNECT_STATUS,
              connect_status, sizeof connect_status) == 0 &&
              bootstrap.boot.state == AA_BTBOOT_CONNECTED &&
              bootstrap.wpp_packets_received == 4u &&
              bootstrap.last_rx_message_id == AA_BTBOOT_MSG_CONNECT_STATUS &&
              bootstrap.last_result == 0 &&
              bootstrap.tx_frames_sent == 3u);
    check("reject wrong RFCOMM channel", aa_vbtd_spp_bootstrap_on_record(
              &bootstrap, AA_VBTD_SPP_EVENT_DATA, 0u, 4u,
              version_packet, version_packet_len) ==
              AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL);
      check("error diagnostics record wrong channel",
            bootstrap.last_channel == 4u &&
            bootstrap.last_result == AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL &&
            bootstrap.errors == 1u);
}

int main(void)
{
    test_vbtd_spp_wpp41_session();
    if (failures != 0u) {
        fprintf(stderr, "%u failure(s)\n", failures);
        return 1;
    }
    puts("aa_vbtd_spp_bootstrap: all checks passed");
    return 0;
}
