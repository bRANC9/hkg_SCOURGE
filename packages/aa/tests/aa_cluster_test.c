/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Fixed-vector tests for the pure Gen5W cluster byte encoders. They never call
 * MICOM, D-Bus, CANService or a transport; output remains inert bytes.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../src/aa_cluster.h"

static int g_failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static bool bytes_are(const uint8_t *bytes, size_t len, const uint8_t *expected,
                      size_t expected_len)
{
    return len == expected_len && memcmp(bytes, expected, len) == 0;
}

static void test_turn_frames(void)
{
    static const uint8_t straight_100m[] = {0x01u, 0x15u, 0x08u, 0x0Du, 0x00u, 0x00u,
                                             0x00u, 0x00u, 0x64u, 0x00u, 0x00u};
    static const uint8_t right_450m[] = {0x01u, 0x15u, 0x08u, 0x43u, 0x00u, 0x00u,
                                          0x0Cu, 0x01u, 0xC2u, 0x00u, 0x00u};
    static const uint8_t right_1234m[] = {0x01u, 0x15u, 0x08u, 0x43u, 0x00u, 0x00u,
                                           0x0Cu, 0x00u, 0x01u, 0x10u, 0x02u};
    uint8_t out[AA_CLUSTER_CAN_FRAME_LEN];
    size_t len = 0u;

    check("straight 100 m exact vector",
          aa_cluster_encode_turn(36u, 100, out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, straight_100m, sizeof straight_100m));
    check("right 450 m uses far type at 400 m",
          aa_cluster_encode_turn(8u, 450, out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, right_450m, sizeof right_450m));
    check("right 1234 m uses 1.2 km",
          aa_cluster_encode_turn(8u, 1234, out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, right_1234m, sizeof right_1234m));
    check("unsupported maneuver fails closed",
          aa_cluster_encode_turn(39u, 100, out, sizeof out, &len) == AA_CLUSTER_ERR_UNSUPPORTED);
    check("negative distance refused",
          aa_cluster_encode_turn(8u, -1, out, sizeof out, &len) == AA_CLUSTER_ERR_RANGE);
    check("small frame buffer refused",
          aa_cluster_encode_turn(8u, 100, out, sizeof out - 1u, &len) == AA_CLUSTER_ERR_BUFFER);
}

static void test_all_supported_maneuvers(void)
{
    static const struct {
        uint32_t maneuver;
        uint8_t near_type;
        uint8_t far_type;
        uint8_t direction;
    } vectors[] = {
        {5u, 0x0Du, 0x47u, 0x2Au},  {7u, 0x0Du, 0x46u, 0x24u},
        {9u, 0x0Du, 0x45u, 0x1Eu},  {6u, 0x0Du, 0x42u, 0x06u},
        {8u, 0x0Du, 0x43u, 0x0Cu},  {10u, 0x0Du, 0x44u, 0x12u},
        {11u, 0x1Fu, 0x48u, 0x24u}, {25u, 0x19u, 0xAEu, 0x24u},
        {26u, 0x19u, 0xADu, 0x0Cu}, {36u, 0x0Du, 0x41u, 0x00u},
    };
    uint8_t out[AA_CLUSTER_CAN_FRAME_LEN];
    size_t len = 0u;

    for (size_t i = 0u; i < sizeof vectors / sizeof vectors[0]; i++) {
        const bool near_ok =
            aa_cluster_encode_turn(vectors[i].maneuver, 399, out, sizeof out, &len) ==
                AA_CLUSTER_OK &&
            len == AA_CLUSTER_CAN_FRAME_LEN && out[3] == vectors[i].near_type &&
            out[6] == vectors[i].direction;
        const bool far_ok =
            aa_cluster_encode_turn(vectors[i].maneuver, 400, out, sizeof out, &len) ==
                AA_CLUSTER_OK &&
            len == AA_CLUSTER_CAN_FRAME_LEN && out[3] == vectors[i].far_type &&
            out[6] == vectors[i].direction;

        check("supported maneuver near/far table", near_ok && far_ok);
    }
}

static void test_clear_and_bar(void)
{
    static const uint8_t clear[] = {0x01u, 0x15u, 0x08u, 0x08u, 0x00u, 0x00u,
                                     0x00u, 0x00u, 0x00u, 0x00u, 0xF0u};
    static const uint8_t bar_300m[] = {0x01u, 0x23u, 0x08u, 0x00u, 0x00u, 0x00u,
                                        0x00u, 0xFFu, 0xFFu, 0x00u, 0x4Bu};
    static const uint8_t bar_399m[] = {0x01u, 0x23u, 0x08u, 0x00u, 0x00u, 0x00u,
                                        0x00u, 0xFFu, 0xFFu, 0x00u, 0x64u};
    static const uint8_t bar_far[] = {0x01u, 0x23u, 0x08u, 0x00u, 0x00u, 0x00u,
                                       0x00u, 0xFFu, 0xFFu, 0x00u, 0x00u};
    uint8_t out[AA_CLUSTER_CAN_FRAME_LEN];
    size_t len = 0u;

    check("clear vector", aa_cluster_encode_turn_clear(out, sizeof out, &len) == AA_CLUSTER_OK &&
                              bytes_are(out, len, clear, sizeof clear));
    check("bar 300 m = 75 percent",
          aa_cluster_encode_bar(300, out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, bar_300m, sizeof bar_300m));
    check("bar rounds up", aa_cluster_encode_bar(399, out, sizeof out, &len) == AA_CLUSTER_OK &&
                                bytes_are(out, len, bar_399m, sizeof bar_399m));
    check("bar disabled at far threshold",
          aa_cluster_encode_bar(400, out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, bar_far, sizeof bar_far));
    check("zero distance keeps minimum visible tick",
          aa_cluster_encode_bar(0, out, sizeof out, &len) == AA_CLUSTER_OK && out[10] == 1u);
    check("negative bar distance refused",
          aa_cluster_encode_bar(-1, out, sizeof out, &len) == AA_CLUSTER_ERR_RANGE);
}

static void test_destination(void)
{
    static const uint8_t km_83[] = {0x01u, 0xE7u, 0x08u, 0x13u, 0x12u, 0x2Eu,
                                     0x00u, 0x00u, 0x08u, 0x09u, 0x00u};
    static const uint8_t exactly_1000m[] = {0x01u, 0xE7u, 0x08u, 0x00u, 0x12u, 0x2Eu,
                                             0x00u, 0x03u, 0xE8u, 0x09u, 0x00u};
    uint8_t out[AA_CLUSTER_CAN_FRAME_LEN];
    size_t len = 0u;

    check("destination 8.3 km ETA exact vector",
          aa_cluster_encode_destination(8300, "18:46", out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, km_83, sizeof km_83));
    check("1000 m stays in metres at strict boundary",
          aa_cluster_encode_destination(1000, "18:46", out, sizeof out, &len) == AA_CLUSTER_OK &&
              bytes_are(out, len, exactly_1000m, sizeof exactly_1000m));
    check("missing ETA is never fabricated",
          aa_cluster_encode_destination(8300, NULL, out, sizeof out, &len) == AA_CLUSTER_ERR_ETA);
    check("invalid ETA refused",
          aa_cluster_encode_destination(8300, "25:61", out, sizeof out, &len) == AA_CLUSTER_ERR_ETA);
    check("negative destination refused",
          aa_cluster_encode_destination(-1, "18:46", out, sizeof out, &len) ==
              AA_CLUSTER_ERR_RANGE);
}

static void test_text(void)
{
    static const uint8_t street[] = {0xF0u, 0x41u, 0x00u, 0xE9u, 0x00u};
    static const uint8_t destination[] = {0xF4u, 0x00u, 0x41u, 0x00u};
    /* U+1F600 encodes as the UTF-16 surrogate pair D83D DE00, little-endian. */
    static const uint8_t emoji[] = {0xF0u, 0x3Du, 0xD8u, 0x00u, 0xDEu};
    aa_cluster_tp_payload payload;

    check("street UTF-16LE prefix and text",
          aa_cluster_encode_text(AA_CLUSTER_TEXT_STREET, "A\xC3\xA9", &payload) ==
                  AA_CLUSTER_OK &&
              payload.message_id == AA_CLUSTER_ID_TEXT &&
              bytes_are(payload.data, payload.len, street, sizeof street));
    check("destination two-byte prefix",
          aa_cluster_encode_text(AA_CLUSTER_TEXT_DESTINATION, "A", &payload) == AA_CLUSTER_OK &&
              bytes_are(payload.data, payload.len, destination, sizeof destination));
    check("supplementary code point uses surrogate pair",
          aa_cluster_encode_text(AA_CLUSTER_TEXT_STREET, "\xF0\x9F\x98\x80", &payload) ==
                  AA_CLUSTER_OK &&
              bytes_are(payload.data, payload.len, emoji, sizeof emoji));
    check("invalid UTF-8 refused",
          aa_cluster_encode_text(AA_CLUSTER_TEXT_STREET, "\xC0\xAF", &payload) ==
              AA_CLUSTER_ERR_TEXT);
    check("unknown text kind refused",
          aa_cluster_encode_text((aa_cluster_text_kind)8, "A", &payload) ==
              AA_CLUSTER_ERR_ARGUMENT);
    check("null text refused",
          aa_cluster_encode_text(AA_CLUSTER_TEXT_STREET, NULL, &payload) == AA_CLUSTER_ERR_ARGUMENT);
}

int main(void)
{
    test_turn_frames();
    test_all_supported_maneuvers();
    test_clear_and_bar();
    test_destination();
    test_text();

    if (g_failures != 0) {
        fprintf(stderr, "aa_cluster: %d check(s) failed\n", g_failures);
        return 1;
    }
    printf("aa_cluster: all checks passed\n");
    return 0;
}
