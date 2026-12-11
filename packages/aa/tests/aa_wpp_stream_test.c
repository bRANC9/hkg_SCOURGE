/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "../transport/aa_wpp_stream.h"

static int failures;
static void check(const char *name, bool ok)
{
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static void test_owner_sequence_fragmented_and_coalesced(void)
{
    aa_wpp_stream stream;
    uint16_t id = 0u;
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = 0u;
    const uint8_t start_response[] = {0x00u, 0x02u, 0x00u, 0x07u, 0x18u, 0x00u};
    const uint8_t info_request[] = {0x00u, 0x00u, 0x00u, 0x02u};
    const uint8_t coalesced[] = {
        0x00u, 0x02u, 0x00u, 0x07u, 0x18u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x02u,
        0x00u, 0x02u, 0x00u, 0x06u, 0x08u, 0x00u
    };

    aa_wpp_stream_reset(&stream, false);
    check("fragment first", aa_wpp_stream_feed(&stream, start_response, 3u) == AA_WPP_STREAM_OK);
    check("fragment waits", aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) ==
                                AA_WPP_STREAM_NEED_MORE);
    check("fragment rest", aa_wpp_stream_feed(&stream, start_response + 3u,
                                               sizeof start_response - 3u) == AA_WPP_STREAM_OK);
    check("start response packet",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_START_RESPONSE && body_len == 2u && body[0] == 0x18u &&
              body[1] == 0u);

    check("empty info request feed",
          aa_wpp_stream_feed(&stream, info_request, sizeof info_request) == AA_WPP_STREAM_OK);
    check("empty info request packet",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_INFO_REQUEST && body_len == 0u);

    check("coalesced feed", aa_wpp_stream_feed(&stream, coalesced, sizeof coalesced) ==
                                AA_WPP_STREAM_OK);
    check("coalesced start response",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_START_RESPONSE && body_len == 2u);
    check("coalesced info request",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_INFO_REQUEST && body_len == 0u);
    check("coalesced connect status",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_CONNECT_STATUS && body_len == 2u && body[0] == 0x08u &&
              body[1] == 0u);
    check("sequence drained", aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) ==
                                  AA_WPP_STREAM_NEED_MORE && stream.packets == 5u);
}

static void test_includes_id_compatibility(void)
{
    aa_wpp_stream stream;
    uint16_t id = 0u;
    uint8_t body[8];
    size_t body_len = 0u;
    const uint8_t packet[] = {0x00u, 0x04u, 0x00u, 0x07u, 0x18u, 0x00u};
    aa_wpp_stream_reset(&stream, true);
    check("includes-id feed", aa_wpp_stream_feed(&stream, packet, sizeof packet) == AA_WPP_STREAM_OK);
    check("includes-id decode",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) == AA_WPP_STREAM_PACKET &&
              id == AA_BTBOOT_MSG_START_RESPONSE && body_len == 2u);
}

static void test_malformed_and_capacity(void)
{
    aa_wpp_stream stream;
    uint16_t id = 0u;
    uint8_t body[AA_BTBOOT_MAX_BODY];
    size_t body_len = 0u;
    const uint8_t malformed[] = {0x01u, 0x01u, 0x00u, 0x07u};
    uint8_t fill[AA_WPP_STREAM_BUFFER_CAP];
    memset(fill, 0, sizeof fill);

    aa_wpp_stream_reset(&stream, false);
    check("malformed feed", aa_wpp_stream_feed(&stream, malformed, sizeof malformed) ==
                                AA_WPP_STREAM_OK);
    check("oversize rejected",
          aa_wpp_stream_next(&stream, &id, body, sizeof body, &body_len) ==
              AA_WPP_STREAM_ERR_LENGTH && stream.len == 0u && stream.errors == 1u);
    check("fill buffer", aa_wpp_stream_feed(&stream, fill, sizeof fill) == AA_WPP_STREAM_OK);
    check("overflow rejected",
          aa_wpp_stream_feed(&stream, (const uint8_t *)"x", 1u) == AA_WPP_STREAM_ERR_BUFFER &&
              stream.len == sizeof fill);
}

int main(void)
{
    test_owner_sequence_fragmented_and_coalesced();
    test_includes_id_compatibility();
    test_malformed_and_capacity();
    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    puts("aa_wpp_stream: all checks passed");
    return 0;
}
