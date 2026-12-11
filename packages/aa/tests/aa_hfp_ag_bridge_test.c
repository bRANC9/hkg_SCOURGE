/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../transport/aa_hfp_ag_bridge.h"

#define EVENT_SIZE 0x60u
#define TX_CAP 1024u

struct fake_event {
    _Alignas(8) uint8_t bytes[EVENT_SIZE];
};

typedef struct {
    uint8_t bytes[TX_CAP];
    size_t len;
    char peer[AA_SPP_RX_PEER_TEXT_CAP];
    unsigned calls;
    bool fail;
} fake_tx;

static unsigned failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static void put_ptr(uint8_t *where, const void *value)
{
    uintptr_t pointer = (uintptr_t)value;
    memcpy(where, &pointer, sizeof pointer);
}

static void put_u64(uint8_t *where, uint64_t value)
{
    memcpy(where, &value, sizeof value);
}

static void put_u32(uint8_t *where, uint32_t value)
{
    memcpy(where, &value, sizeof value);
}

static void make_event(struct fake_event *event, const char *peer, const char *uuid,
                       const uint8_t *payload, uint32_t payload_len,
                       uint64_t peer_len, uint64_t uuid_len)
{
    memset(event, 0, sizeof *event);
    put_ptr(event->bytes + AA_SPP_RX_EVENT_OFF_PEER_PTR, peer);
    put_u64(event->bytes + AA_SPP_RX_EVENT_OFF_PEER_LEN, peer_len);
    put_ptr(event->bytes + AA_SPP_RX_EVENT_OFF_UUID_PTR, uuid);
    put_u64(event->bytes + AA_SPP_RX_EVENT_OFF_UUID_LEN, uuid_len);
    put_ptr(event->bytes + AA_SPP_RX_EVENT_OFF_PAYLOAD_PTR, payload);
    put_u32(event->bytes + AA_SPP_RX_EVENT_OFF_PAYLOAD_LEN, payload_len);
}

static int fake_send(void *context, const char *peer, const uint8_t *data, size_t length)
{
    fake_tx *tx = (fake_tx *)context;
    if (tx == NULL || peer == NULL || data == NULL || length == 0u || tx->fail ||
        length > sizeof tx->bytes - tx->len)
        return -1;
    memcpy(tx->bytes + tx->len, data, length);
    tx->len += length;
    tx->calls++;
    (void)snprintf(tx->peer, sizeof tx->peer, "%s", peer);
    return 0;
}

static bool tx_equals(const fake_tx *tx, const char *expected)
{
    const size_t n = strlen(expected);
    return tx->len == n && memcmp(tx->bytes, expected, n) == 0;
}

static void test_event_decode_and_hfp_slc(void)
{
    static const char peer[] = "AA:BB:CC:DD:EE:FF";
    static const char hfp_uuid[] = "0000111F-0000-1000-8000-00805F9B34FB";
    static const char aa_uuid[] = "4DE17A00-52CB-11E6-BDF4-0800200C9A66";
    static const uint8_t slc[] =
        "AT+BRSF=4096\rAT+CIND=?\rAT+CIND?\rAT+CMER=3,0,0,1\r";
    static const char expected[] =
        "\r\n+BRSF: 0\r\n\r\nOK\r\n"
        "\r\n+CIND: (\"service\",(0,1)),(\"call\",(0,1)),"
        "(\"callsetup\",(0-3)),(\"callheld\",(0-2)),"
        "(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))"
        "\r\n\r\nOK\r\n"
        "\r\n+CIND: 1,0,0,0,5,0,5\r\n\r\nOK\r\n"
        "\r\nOK\r\n";
    struct fake_event event;
    aa_spp_rx_event decoded;
    aa_hfp_ag_bridge bridge;
    fake_tx tx = {0};

    make_event(&event, peer, hfp_uuid, slc, (uint32_t)(sizeof slc - 1u),
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("decode HFP event",
          aa_spp_rx_event_decode(event.bytes, sizeof event.bytes, &decoded) == AA_SPP_RX_EVENT_OK &&
              decoded.uuid_kind == AA_SPP_RX_UUID_HFP_AG && decoded.payload_len == sizeof slc - 1u &&
              strcmp(decoded.peer, peer) == 0);

    aa_hfp_ag_bridge_reset(&bridge);
    check("bridge HFP SLC event",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_OK);
    check("HFP SLC output", tx_equals(&tx, expected));
    check("HFP peer routed", strcmp(tx.peer, peer) == 0);
    check("SLC ready", aa_hfp_ag_bridge_slc_ready(&bridge));
    check("event and TX counters", bridge.events_in == 1u && bridge.tx_frames == 1u &&
                                         bridge.tx_bytes == strlen(expected));

    make_event(&event, peer, aa_uuid, slc, (uint32_t)(sizeof slc - 1u),
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("AA service ignored by HFP bridge",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_IGNORED);
    check("ignored AA does not transmit", tx.calls == 1u && bridge.events_ignored == 1u);
}

static void test_fragmented_input_and_peer_reset(void)
{
    static const char hfp_uuid[] = "0000111f-0000-1000-8000-00805f9b34fb";
    static const char peer_a[] = "AA:BB:CC:DD:EE:01";
    static const char peer_b[] = "AA:BB:CC:DD:EE:02";
    static const uint8_t first[] = "AT+BRSF=12";
    static const uint8_t second[] = "\rAT+CIND=?\rAT+CIND?\rAT+CMER=3,0,0,0\r";
    struct fake_event event;
    aa_hfp_ag_bridge bridge;
    fake_tx tx = {0};

    aa_hfp_ag_bridge_reset(&bridge);
    make_event(&event, peer_a, hfp_uuid, first, sizeof first - 1u,
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("fragmented SLC prefix accepted",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_OK);
    check("partial AT has no TX", tx.len == 0u && !aa_hfp_ag_bridge_slc_ready(&bridge));

    make_event(&event, peer_b, hfp_uuid, second, sizeof second - 1u,
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("peer switch starts clean SLC",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_OK);
    check("new peer not ready without BRSF",
          strcmp(bridge.peer, peer_b) == 0 && !aa_hfp_ag_bridge_slc_ready(&bridge));

    make_event(&event, peer_b, hfp_uuid, (const uint8_t *)"AT+BRSF=12\r",
               (uint32_t)strlen("AT+BRSF=12\r"), AA_SPP_RX_PEER_LEN,
               AA_SPP_RX_UUID_TEXT_LEN);
    (void)aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx);
    check("new peer BRSF retained", bridge.slc.hf_features == 12u);
    make_event(&event, peer_b, hfp_uuid, second, sizeof second - 1u,
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("new peer completes SLC",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_OK &&
              aa_hfp_ag_bridge_slc_ready(&bridge));
}

static void test_bounds_and_tx_failure(void)
{
    static const char peer[] = "AA:BB:CC:DD:EE:FF";
    static const char hfp_uuid[] = "0000111F-0000-1000-8000-00805F9B34FB";
    static const uint8_t command[] = "AT+BRSF=1\r";
    struct fake_event event;
    aa_spp_rx_event decoded;
    aa_hfp_ag_bridge bridge;
    fake_tx tx = {0};
    uint8_t too_large[AA_SPP_RX_MAX_PAYLOAD + 1u];

    make_event(&event, peer, hfp_uuid, command, sizeof command - 1u,
               AA_SPP_RX_PEER_LEN - 1u, AA_SPP_RX_UUID_TEXT_LEN);
    check("bad peer length rejected",
          aa_spp_rx_event_decode(event.bytes, sizeof event.bytes, &decoded) ==
              AA_SPP_RX_EVENT_ERR_PEER);
    check("short event rejected",
          aa_spp_rx_event_decode(event.bytes, AA_SPP_RX_EVENT_MIN_SIZE - 1u, &decoded) ==
              AA_SPP_RX_EVENT_ERR_SIZE);

    memset(too_large, 'A', sizeof too_large);
    make_event(&event, peer, hfp_uuid, too_large, (uint32_t)sizeof too_large,
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("oversize event rejected",
          aa_spp_rx_event_decode(event.bytes, sizeof event.bytes, &decoded) ==
              AA_SPP_RX_EVENT_ERR_PAYLOAD);

    aa_hfp_ag_bridge_reset(&bridge);
    tx.fail = true;
    make_event(&event, peer, hfp_uuid, command, sizeof command - 1u,
               AA_SPP_RX_PEER_LEN, AA_SPP_RX_UUID_TEXT_LEN);
    check("TX failure surfaced",
          aa_hfp_ag_bridge_feed_event(&bridge, event.bytes, sizeof event.bytes,
                                      fake_send, &tx) == AA_HFP_AG_BRIDGE_ERR_SEND);
    check("TX failure poisons session", bridge.failed &&
                                             aa_hfp_ag_bridge_feed_event(&bridge, event.bytes,
                                                                         sizeof event.bytes,
                                                                         fake_send, &tx) ==
                                                 AA_HFP_AG_BRIDGE_ERR_STATE);
}

int main(void)
{
    test_event_decode_and_hfp_slc();
    test_fragmented_input_and_peer_reset();
    test_bounds_and_tx_failure();
    if (failures != 0u) {
        fprintf(stderr, "%u HFP-AG bridge test(s) failed\n", failures);
        return 1;
    }
    puts("PASS: synthetic SPP event -> HFP-AG SLC -> TX callback (host-only)");
    return 0;
}
