/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_hfp_ag_bridge.h"

#include <string.h>

static bool peer_equal(const char *left, const char *right)
{
    return memcmp(left, right, AA_SPP_RX_PEER_LEN) == 0;
}

void aa_hfp_ag_bridge_reset(aa_hfp_ag_bridge *bridge)
{
    if (bridge == NULL)
        return;
    memset(bridge, 0, sizeof *bridge);
    aa_hfp_ag_reset(&bridge->slc);
}

aa_hfp_ag_bridge_status aa_hfp_ag_bridge_feed_event(
    aa_hfp_ag_bridge *bridge, const void *event, size_t event_size,
    aa_hfp_ag_bridge_send_fn send, void *send_context)
{
    aa_spp_rx_event decoded;
    aa_spp_rx_event_status event_status;
    size_t offset = 0u;

    if (bridge == NULL || send == NULL)
        return AA_HFP_AG_BRIDGE_ERR_ARGUMENT;
    if (bridge->failed)
        return AA_HFP_AG_BRIDGE_ERR_STATE;
    event_status = aa_spp_rx_event_decode(event, event_size, &decoded);
    if (event_status == AA_SPP_RX_EVENT_IGNORED) {
        bridge->events_ignored++;
        return AA_HFP_AG_BRIDGE_IGNORED;
    }
    if (event_status != AA_SPP_RX_EVENT_OK)
        return AA_HFP_AG_BRIDGE_ERR_EVENT;
    bridge->events_in++;
    if (decoded.uuid_kind != AA_SPP_RX_UUID_HFP_AG) {
        bridge->events_ignored++;
        return AA_HFP_AG_BRIDGE_IGNORED;
    }

    if (!bridge->peer_valid || !peer_equal(bridge->peer, decoded.peer)) {
        aa_hfp_ag_reset(&bridge->slc);
        memcpy(bridge->peer, decoded.peer, sizeof bridge->peer);
        bridge->peer_valid = true;
    }

    for (;;) {
        uint8_t response[AA_HFP_AG_RESPONSE_CAP];
        size_t consumed = 0u;
        size_t response_len = 0u;
        const uint8_t *input = offset < decoded.payload_len ? decoded.payload + offset : NULL;
        const size_t input_len = decoded.payload_len - offset;
        aa_hfp_ag_status status = aa_hfp_ag_feed(&bridge->slc, input, input_len,
                                                 &consumed, response, sizeof response,
                                                 &response_len);
        offset += consumed;
        if (response_len != 0u) {
            if (send(send_context, bridge->peer, response, response_len) != 0) {
                bridge->failed = true;
                return AA_HFP_AG_BRIDGE_ERR_SEND;
            }
            bridge->tx_frames++;
            bridge->tx_bytes += (uint32_t)response_len;
        }
        if (status < AA_HFP_AG_OK) {
            bridge->failed = true;
            return AA_HFP_AG_BRIDGE_ERR_STATE;
        }
        if (status == AA_HFP_AG_OUTPUT_FULL) {
            /* The core retains a completed line if its reply did not fit. Drain
             * it with an empty input on the next iteration before continuing. */
            if (consumed == 0u && response_len == 0u) {
                bridge->failed = true;
                return AA_HFP_AG_BRIDGE_ERR_STATE;
            }
            continue;
        }
        if (offset >= decoded.payload_len || status == AA_HFP_AG_NEED_MORE)
            return AA_HFP_AG_BRIDGE_OK;
        if (consumed == 0u && response_len == 0u) {
            bridge->failed = true;
            return AA_HFP_AG_BRIDGE_ERR_STATE;
        }
    }
}

bool aa_hfp_ag_bridge_slc_ready(const aa_hfp_ag_bridge *bridge)
{
    return bridge != NULL && !bridge->failed && aa_hfp_ag_slc_ready(&bridge->slc);
}
