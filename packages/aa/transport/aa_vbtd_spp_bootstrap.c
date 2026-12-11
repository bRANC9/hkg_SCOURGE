/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_vbtd_spp_bootstrap.h"

#include <string.h>

static aa_vbtd_spp_bootstrap_status send_packet(aa_vbtd_spp_bootstrap *bootstrap,
                                                uint16_t channel,
                                                const uint8_t *packet,
                                                size_t packet_len)
{
    uint8_t frame[AA_VBTD_SPP_TX_FRAME_SIZE];
    const aa_vbtd_spp_status encoded = aa_vbtd_spp_fifo_encode_tx(
        channel, packet, packet_len, frame);
    if (encoded != AA_VBTD_SPP_OK)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_TX;
    if (bootstrap->send_tx(bootstrap->send_context, frame) != 0)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_TX;
    if (packet_len >= AA_BTBOOT_HEADER_LEN)
        bootstrap->last_tx_message_id =
            (uint16_t)(((uint16_t)packet[2] << 8) | packet[3]);
    bootstrap->tx_frames_sent++;
    return AA_VBTD_SPP_BOOTSTRAP_OK;
}

static aa_vbtd_spp_bootstrap_status start_session(aa_vbtd_spp_bootstrap *bootstrap,
                                                  uint16_t channel)
{
    aa_btboot_reset(&bootstrap->boot);
    aa_btboot_set_framing(&bootstrap->boot,
                          bootstrap->length_includes_message_id != 0);
    const aa_btboot_status credentials = aa_btboot_set_credentials(
        &bootstrap->boot, &bootstrap->info);
    if (credentials != AA_BTBOOT_OK)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    const aa_btboot_status begun = aa_btboot_begin_wpp41(
        &bootstrap->boot, &bootstrap->start, bootstrap->ap_channel_mhz,
        packet, sizeof packet, &packet_len);
    if (begun != AA_BTBOOT_OK)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT;
    aa_wpp_stream_reset(&bootstrap->stream,
                        bootstrap->length_includes_message_id != 0);
    bootstrap->rfcomm_channel = channel;
    bootstrap->opened = 1;
    const aa_vbtd_spp_bootstrap_status sent = send_packet(
        bootstrap, channel, packet, packet_len);
    if (sent != AA_VBTD_SPP_BOOTSTRAP_OK)
        bootstrap->opened = 0;
    return sent;
}

static aa_vbtd_spp_bootstrap_status handle_wpp(aa_vbtd_spp_bootstrap *bootstrap,
                                               uint16_t channel,
                                               const uint8_t *data, size_t len)
{
    if (!bootstrap->opened || channel != bootstrap->rfcomm_channel)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL;
    if (len != 0u) {
        const aa_wpp_stream_status fed = aa_wpp_stream_feed(
            &bootstrap->stream, data, len);
        if (fed != AA_WPP_STREAM_OK)
            return AA_VBTD_SPP_BOOTSTRAP_ERR_STREAM;
    }

    for (;;) {
        uint16_t message_id = 0u;
        uint8_t body[AA_BTBOOT_MAX_BODY];
        size_t body_len = 0u;
        const aa_wpp_stream_status parsed = aa_wpp_stream_next(
            &bootstrap->stream, &message_id, body, sizeof body, &body_len);
        if (parsed == AA_WPP_STREAM_NEED_MORE)
            return AA_VBTD_SPP_BOOTSTRAP_OK;
        if (parsed != AA_WPP_STREAM_PACKET)
            return AA_VBTD_SPP_BOOTSTRAP_ERR_STREAM;

        bootstrap->wpp_packets_received++;
        bootstrap->last_rx_message_id = message_id;
        uint8_t reply[AA_BTBOOT_MAX_PACKET];
        size_t reply_len = 0u;
        const aa_btboot_status handled = aa_btboot_on_packet(
            &bootstrap->boot, message_id, body, body_len,
            reply, sizeof reply, &reply_len);
        if (handled != AA_BTBOOT_OK)
            return AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT;
        if (reply_len != 0u) {
            const aa_vbtd_spp_bootstrap_status sent = send_packet(
                bootstrap, channel, reply, reply_len);
            if (sent != AA_VBTD_SPP_BOOTSTRAP_OK)
                return sent;
        }
    }
}

aa_vbtd_spp_bootstrap_status aa_vbtd_spp_bootstrap_init(
    aa_vbtd_spp_bootstrap *bootstrap, const aa_btboot_start *start,
    const aa_btboot_info *info, uint32_t ap_channel_mhz,
    int length_includes_message_id, aa_vbtd_spp_tx_frame_fn send_tx,
    void *send_context)
{
    if (bootstrap == NULL || start == NULL || info == NULL || send_tx == NULL)
        return AA_VBTD_SPP_BOOTSTRAP_ERR_ARGUMENT;
    memset(bootstrap, 0, sizeof *bootstrap);
    aa_btboot_reset(&bootstrap->boot);
    aa_wpp_stream_reset(&bootstrap->stream, length_includes_message_id != 0);
    bootstrap->start = *start;
    bootstrap->info = *info;
    bootstrap->ap_channel_mhz = ap_channel_mhz;
    bootstrap->length_includes_message_id = length_includes_message_id != 0;
    bootstrap->send_tx = send_tx;
    bootstrap->send_context = send_context;
    /* Validate before the first VBTD open event, without keeping a live session. */
    if (aa_btboot_set_credentials(&bootstrap->boot, info) != AA_BTBOOT_OK) {
        bootstrap->errors++;
        return AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT;
    }
    aa_btboot_reset(&bootstrap->boot);
    return AA_VBTD_SPP_BOOTSTRAP_OK;
}

int aa_vbtd_spp_bootstrap_on_record(void *context, uint16_t event,
                                    uint16_t arg, uint16_t channel,
                                    const uint8_t *payload, size_t payload_len)
{
    (void)arg;
    aa_vbtd_spp_bootstrap *bootstrap = context;
    if (bootstrap == NULL || (payload == NULL && payload_len != 0u))
        return (int)AA_VBTD_SPP_BOOTSTRAP_ERR_ARGUMENT;
    bootstrap->records_received++;
    bootstrap->last_event = event;
    bootstrap->last_arg = arg;
    bootstrap->last_channel = channel;
    bootstrap->last_payload_len = payload_len;
    bootstrap->last_result = AA_VBTD_SPP_BOOTSTRAP_OK;
    if (event == AA_VBTD_SPP_EVENT_DATA)
        bootstrap->last_rx_message_id = 0u;
    aa_vbtd_spp_bootstrap_status status = AA_VBTD_SPP_BOOTSTRAP_OK;
    if (event == AA_VBTD_SPP_EVENT_OPEN) {
        if (channel == 0u)
            status = AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL;
        else
            status = start_session(bootstrap, channel);
    } else if (event == AA_VBTD_SPP_EVENT_DATA) {
        status = handle_wpp(bootstrap, channel, payload, payload_len);
    }
    if (status != AA_VBTD_SPP_BOOTSTRAP_OK) {
        bootstrap->last_result = (int)status;
        bootstrap->errors++;
        return (int)status;
    }
    return 0;
}

const char *aa_vbtd_spp_bootstrap_status_name(aa_vbtd_spp_bootstrap_status status)
{
    switch (status) {
    case AA_VBTD_SPP_BOOTSTRAP_OK: return "ok";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_ARGUMENT: return "argument";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_STATE: return "state";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT: return "bootstrap";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_STREAM: return "stream";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_TX: return "tx";
    case AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL: return "channel";
    }
    return "unknown";
}
