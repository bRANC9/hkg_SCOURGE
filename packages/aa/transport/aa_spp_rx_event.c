/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_spp_rx_event.h"

#include <stdbool.h>
#include <string.h>

static const char HFP_AG_UUID[] = "0000111F-0000-1000-8000-00805F9B34FB";
static const char ANDROID_AUTO_UUID[] = "4DE17A00-52CB-11E6-BDF4-0800200C9A66";

static char ascii_upper(char value)
{
    if (value >= 'a' && value <= 'z')
        return (char)(value - ('a' - 'A'));
    return value;
}

static bool uuid_equal(const char *uuid, const char *known)
{
    size_t i;

    for (i = 0u; i < AA_SPP_RX_UUID_TEXT_LEN; i++) {
        if (ascii_upper(uuid[i]) != known[i])
            return false;
    }
    return true;
}

static bool peer_valid(const char *peer)
{
    size_t i;

    for (i = 0u; i < AA_SPP_RX_PEER_LEN; i++) {
        const unsigned char value = (unsigned char)peer[i];
        if (i % 3u == 2u) {
            if (value != ':')
                return false;
        } else if (!((value >= '0' && value <= '9') ||
                     (ascii_upper((char)value) >= 'A' && ascii_upper((char)value) <= 'F'))) {
            return false;
        }
    }
    return true;
}

aa_spp_rx_event_status aa_spp_rx_event_decode(const void *event, size_t event_size,
                                               aa_spp_rx_event *decoded)
{
    const uint8_t *bytes = (const uint8_t *)event;
    const char *peer = NULL;
    const char *uuid = NULL;
    uint64_t peer_len = 0u;
    uint64_t uuid_len = 0u;
    uint32_t payload_len = 0u;
    uintptr_t pointer = 0u;

    if (decoded != NULL)
        memset(decoded, 0, sizeof *decoded);
    if (event == NULL || decoded == NULL)
        return AA_SPP_RX_EVENT_ERR_ARGUMENT;
    if (event_size < AA_SPP_RX_EVENT_MIN_SIZE)
        return AA_SPP_RX_EVENT_ERR_SIZE;

    memcpy(&pointer, bytes + AA_SPP_RX_EVENT_OFF_PEER_PTR, sizeof pointer);
    memcpy(&peer_len, bytes + AA_SPP_RX_EVENT_OFF_PEER_LEN, sizeof peer_len);
    if (pointer == 0u || peer_len != AA_SPP_RX_PEER_LEN)
        return AA_SPP_RX_EVENT_ERR_PEER;
    peer = (const char *)pointer;
    if (!peer_valid(peer))
        return AA_SPP_RX_EVENT_ERR_PEER;

    pointer = 0u;
    memcpy(&pointer, bytes + AA_SPP_RX_EVENT_OFF_UUID_PTR, sizeof pointer);
    memcpy(&uuid_len, bytes + AA_SPP_RX_EVENT_OFF_UUID_LEN, sizeof uuid_len);
    if (pointer == 0u || uuid_len != AA_SPP_RX_UUID_TEXT_LEN)
        return AA_SPP_RX_EVENT_IGNORED;
    uuid = (const char *)pointer;

    if (uuid_equal(uuid, HFP_AG_UUID)) {
        decoded->uuid_kind = AA_SPP_RX_UUID_HFP_AG;
    } else if (uuid_equal(uuid, ANDROID_AUTO_UUID)) {
        decoded->uuid_kind = AA_SPP_RX_UUID_ANDROID_AUTO;
    } else {
        return AA_SPP_RX_EVENT_IGNORED;
    }

    pointer = 0u;
    memcpy(&pointer, bytes + AA_SPP_RX_EVENT_OFF_PAYLOAD_PTR, sizeof pointer);
    memcpy(&payload_len, bytes + AA_SPP_RX_EVENT_OFF_PAYLOAD_LEN, sizeof payload_len);
    if (pointer == 0u || payload_len == 0u || payload_len > AA_SPP_RX_MAX_PAYLOAD)
        return AA_SPP_RX_EVENT_ERR_PAYLOAD;

    memcpy(decoded->peer, peer, AA_SPP_RX_PEER_LEN);
    decoded->peer[AA_SPP_RX_PEER_LEN] = '\0';
    decoded->payload = (const uint8_t *)pointer;
    decoded->payload_len = (size_t)payload_len;
    return AA_SPP_RX_EVENT_OK;
}
