/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "../transport/aa_vbtd_spp_fifo.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define CAPTURED_MAX 8u

typedef struct {
    size_t count;
    struct {
        uint16_t event;
        uint16_t arg;
        uint16_t channel;
        size_t payload_len;
        uint8_t payload[AA_VBTD_SPP_MAX_PAYLOAD];
    } records[CAPTURED_MAX];
} capture;

static unsigned failures;

static void check(const char *name, bool condition)
{
    if (!condition) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static void put_le16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value & 0xffu);
    p[1] = (uint8_t)(value >> 8);
}

static int capture_record(void *context, uint16_t event, uint16_t arg,
                          uint16_t channel, const uint8_t *payload,
                          size_t payload_len)
{
    capture *out = context;
    if (out == NULL || out->count >= CAPTURED_MAX ||
        payload_len > AA_VBTD_SPP_MAX_PAYLOAD ||
        (payload == NULL && payload_len != 0u))
        return -1;
    const size_t index = out->count++;
    out->records[index].event = event;
    out->records[index].arg = arg;
    out->records[index].channel = channel;
    out->records[index].payload_len = payload_len;
    if (payload_len != 0u)
        memcpy(out->records[index].payload, payload, payload_len);
    return 0;
}

static size_t make_rx_record(uint8_t *out, uint16_t event, uint16_t arg,
                             uint16_t channel, const uint8_t *payload,
                             size_t payload_len)
{
    put_le16(out, event);
    put_le16(out + 2u, (uint16_t)payload_len);
    put_le16(out + 4u, arg);
    put_le16(out + 6u, channel);
    if (payload_len != 0u)
        memcpy(out + AA_VBTD_SPP_RX_HEADER_LEN, payload, payload_len);
    return AA_VBTD_SPP_RX_HEADER_LEN + payload_len;
}

static void test_fragmented_and_multiple_records(void)
{
    aa_vbtd_spp_fifo fifo;
    capture got = {0};
    size_t records = 0u;
    uint8_t wire[AA_VBTD_SPP_RX_HEADER_LEN + 3u];
    const uint8_t data[] = {0x02u, 0x00u, 0x55u};
    const size_t wire_len = make_rx_record(wire, AA_VBTD_SPP_EVENT_OPEN,
                                           0u, 3u, NULL, 0u);

    aa_vbtd_spp_fifo_reset(&fifo);
    check("feed partial open marker", aa_vbtd_spp_fifo_feed(
              &fifo, wire, 4u, capture_record, &got, &records) == AA_VBTD_SPP_OK &&
              records == 0u && fifo.used == 4u);
    check("finish open marker", aa_vbtd_spp_fifo_feed(
              &fifo, wire + 4u, wire_len - 4u, capture_record, &got, &records) ==
              AA_VBTD_SPP_OK && records == 1u && got.count == 1u &&
              got.records[0].event == AA_VBTD_SPP_EVENT_OPEN &&
              got.records[0].channel == 3u && got.records[0].payload_len == 0u);

    const size_t data_len = make_rx_record(wire, AA_VBTD_SPP_EVENT_DATA,
                                           7u, 3u, data, sizeof data);
    uint8_t joined[2u * (AA_VBTD_SPP_RX_HEADER_LEN + 3u)];
    memcpy(joined, wire, data_len);
    const size_t marker_len = make_rx_record(joined + data_len,
                                             AA_VBTD_SPP_EVENT_TX_THREAD,
                                             0u, 0u, NULL, 0u);
    check("split data record", aa_vbtd_spp_fifo_feed(
              &fifo, joined, 9u, capture_record, &got, &records) == AA_VBTD_SPP_OK &&
              records == 0u);
    check("finish data plus marker", aa_vbtd_spp_fifo_feed(
              &fifo, joined + 9u, data_len + marker_len - 9u,
              capture_record, &got, &records) == AA_VBTD_SPP_OK &&
              records == 2u && got.count == 3u &&
              got.records[1].event == AA_VBTD_SPP_EVENT_DATA &&
              got.records[1].arg == 7u && got.records[1].channel == 3u &&
              got.records[1].payload_len == sizeof data &&
              memcmp(got.records[1].payload, data, sizeof data) == 0 &&
              got.records[2].event == AA_VBTD_SPP_EVENT_TX_THREAD &&
              fifo.records == 3u && fifo.used == 0u);
}

static int reject_record(void *context, uint16_t event, uint16_t arg,
                         uint16_t channel, const uint8_t *payload,
                         size_t payload_len)
{
    (void)context; (void)event; (void)arg; (void)channel; (void)payload; (void)payload_len;
    return -1;
}

static void test_oversize_and_callback_failure(void)
{
    aa_vbtd_spp_fifo fifo;
    capture got = {0};
    size_t records = 0u;
    uint8_t header[AA_VBTD_SPP_RX_HEADER_LEN] = {0};
    put_le16(header, AA_VBTD_SPP_EVENT_DATA);
    put_le16(header + 2u, (uint16_t)(AA_VBTD_SPP_MAX_PAYLOAD + 1u));
    aa_vbtd_spp_fifo_reset(&fifo);
    check("reject oversized record", aa_vbtd_spp_fifo_feed(
              &fifo, header, sizeof header, capture_record, &got, &records) ==
              AA_VBTD_SPP_ERR_LENGTH && fifo.errors == 1u && fifo.used == 0u &&
              got.count == 0u);

    uint8_t marker[AA_VBTD_SPP_RX_HEADER_LEN];
    (void)make_rx_record(marker, AA_VBTD_SPP_EVENT_OPEN, 0u, 3u, NULL, 0u);
    aa_vbtd_spp_fifo_reset(&fifo);
    check("surface callback failure", aa_vbtd_spp_fifo_feed(
              &fifo, marker, sizeof marker, reject_record, NULL, &records) ==
              AA_VBTD_SPP_ERR_CALLBACK && fifo.errors == 1u && fifo.used == 0u);
}

static int reject_data(void *context, uint16_t event, uint16_t arg,
                       uint16_t channel, const uint8_t *payload, size_t len)
{
    if (event == AA_VBTD_SPP_EVENT_DATA)
        return -1;
    return capture_record(context, event, arg, channel, payload, len);
}

static void test_callback_failure_preserves_next_record(void)
{
    aa_vbtd_spp_fifo fifo;
    aa_vbtd_spp_fifo_reset(&fifo);
    capture got = {0};
    size_t records = 0u;
    uint8_t wire[3u * AA_VBTD_SPP_RX_HEADER_LEN];
    size_t len = make_rx_record(wire, AA_VBTD_SPP_EVENT_DATA, 0u, 4u, NULL, 0u);
    len += make_rx_record(wire + len, AA_VBTD_SPP_EVENT_OPEN, 0u, 3u, NULL, 0u);
    len += make_rx_record(wire + len, AA_VBTD_SPP_EVENT_TX_THREAD, 0u, 0u, NULL, 0u);
    check("deliver subsequent complete record and retain partial record",
          aa_vbtd_spp_fifo_feed(&fifo, wire, len - 2u, reject_data, &got, &records) ==
              AA_VBTD_SPP_ERR_CALLBACK && records == 1u && got.count == 1u &&
              got.records[0].event == AA_VBTD_SPP_EVENT_OPEN &&
              fifo.errors == 1u && fifo.used == AA_VBTD_SPP_RX_HEADER_LEN - 2u);
    check("complete retained record on next feed",
          aa_vbtd_spp_fifo_feed(&fifo, wire + len - 2u, 2u, reject_data, &got, &records) ==
              AA_VBTD_SPP_OK && records == 1u && got.count == 2u &&
              got.records[1].event == AA_VBTD_SPP_EVENT_TX_THREAD);
}

static void test_tx_frame(void)
{
    uint8_t frame[AA_VBTD_SPP_TX_FRAME_SIZE];
    const uint8_t payload[] = {0xdeu, 0xadu, 0xbeu, 0xefu};
    check("encode fixed TX frame", aa_vbtd_spp_fifo_encode_tx(
              3u, payload, sizeof payload, frame) == AA_VBTD_SPP_OK &&
              frame[0] == 3u && frame[1] == 0u &&
              frame[2] == sizeof payload && frame[3] == 0u &&
              memcmp(frame + 4u, payload, sizeof payload) == 0 &&
              frame[4u + sizeof payload] == 0u &&
              frame[AA_VBTD_SPP_TX_FRAME_SIZE - 1u] == 0u);
    check("reject empty TX frame", aa_vbtd_spp_fifo_encode_tx(
              0x1234u, NULL, 0u, frame) == AA_VBTD_SPP_ERR_LENGTH);
    uint8_t full_payload[AA_VBTD_SPP_MAX_PAYLOAD];
    memset(full_payload, 0xa5, sizeof full_payload);
    check("accept maximum TX frame", aa_vbtd_spp_fifo_encode_tx(
              0x1234u, full_payload, sizeof full_payload, frame) == AA_VBTD_SPP_OK &&
              frame[0] == 0x34u && frame[1] == 0x12u &&
              frame[2] == 0u && frame[3] == 4u &&
              memcmp(frame + 4u, full_payload, sizeof full_payload) == 0);
    check("reject oversized TX", aa_vbtd_spp_fifo_encode_tx(
              1u, payload, AA_VBTD_SPP_MAX_PAYLOAD + 1u, frame) ==
              AA_VBTD_SPP_ERR_LENGTH);
}

int main(void)
{
    test_fragmented_and_multiple_records();
    test_oversize_and_callback_failure();
    test_callback_failure_preserves_next_record();
    test_tx_frame();
    if (failures != 0u) {
        fprintf(stderr, "%u failure(s)\n", failures);
        return 1;
    }
    puts("aa_vbtd_spp_fifo: all checks passed");
    return 0;
}
