/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Standalone tests for the RFCOMM layer: the canonical SABM/UA frames, both
 * length forms, the GSM 07.10 FCS, the multiplexer handshake a phone performs
 * (SABM, PN, SABM N, MSC), credit-based data flow, and the resynchronisation
 * path.  No Bluetooth stack and no phone are involved.
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_rfcomm.h"

static int g_failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        g_failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static size_t hex_to_bytes(const char *hex, uint8_t *out, size_t cap)
{
    const size_t hex_len = strlen(hex);
    size_t count = 0u;
    size_t i = 0u;

    while (i < hex_len) {
        unsigned value = 0u;

        if (hex[i] == ' ') {
            i++;
            continue;
        }
        if (sscanf(hex + i, "%2x", &value) != 1 || count >= cap)
            return 0u;
        out[count++] = (uint8_t)value;
        i += 2u;
    }
    return count;
}

static bool bytes_are(const uint8_t *buf, size_t len, const char *hex)
{
    uint8_t want[64];
    const size_t want_len = hex_to_bytes(hex, want, sizeof want);

    return want_len == len && memcmp(buf, want, len) == 0;
}

/* Feed a hex string to the server and return the reply as bytes. */
static size_t feed_hex(aa_rfcomm_server *srv, const char *hex, uint8_t *reply, size_t cap,
                       aa_rfcomm_stream *app)
{
    uint8_t packet[AA_RFCOMM_MAX_FRAME];
    const size_t packet_len = hex_to_bytes(hex, packet, sizeof packet);
    size_t reply_len = 0u;

    if (packet_len == 0u)
        return 0u;
    if (aa_rfcomm_server_consume(srv, packet, packet_len, reply, cap, &reply_len, app) !=
        AA_RFCOMM_OK)
        return 0u;
    return reply_len;
}

static size_t encode_frame(uint8_t dlci, bool command, uint8_t type, bool pf, const uint8_t *info,
                           size_t info_len, uint8_t *out, size_t cap)
{
    size_t written = 0u;

    if (aa_rfcomm_encode(dlci, command, type, pf, info, info_len, out, cap, &written) !=
        AA_RFCOMM_OK)
        return 0u;
    return written;
}

static void test_known_frames(void)
{
    uint8_t frame[64];
    size_t len = 0u;
    aa_rfcomm_frame decoded;

    /* The frame every RFCOMM trace opens with: SABM on DLCI 0, P bit set. */
    check("sabm encode",
          aa_rfcomm_encode(0u, true, AA_RFCOMM_SABM, true, NULL, 0u, frame, sizeof frame, &len) ==
                  AA_RFCOMM_OK &&
              bytes_are(frame, len, "03 3F 01 1C"));

    check("sabm decode",
          aa_rfcomm_decode(frame, len, &decoded, &len) == AA_RFCOMM_OK && decoded.dlci == 0u &&
              decoded.type == AA_RFCOMM_SABM && decoded.pf && decoded.command &&
              decoded.info_len == 0u);

    /* The second frame of every RFCOMM trace, and the second FCS anchor: the
     * UA that answers the SABM above. */
    {
        uint8_t ua[16];
        size_t ua_len = 0u;

        check("ua encode",
              aa_rfcomm_encode(0u, true, AA_RFCOMM_UA, true, NULL, 0u, ua, sizeof ua, &ua_len) ==
                      AA_RFCOMM_OK &&
                  bytes_are(ua, ua_len, "03 73 01 D7"));

        /* A response: C/R clear, F bit mirrored. */
        check("ua response form",
              aa_rfcomm_encode(0u, false, AA_RFCOMM_UA, true, NULL, 0u, ua, sizeof ua, &ua_len) ==
                      AA_RFCOMM_OK &&
                  ua_len == 4u && ua[0] == 0x01u && ua[1] == 0x73u && aa_rfcomm_fcs_ok(ua, ua_len));
    }

    check("uih keeps its shape",
          aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, true, (const uint8_t *)"A", 1u, frame,
                           sizeof frame, &len) == AA_RFCOMM_OK &&
              frame[1] == 0xEFu);
}

static void test_fcs(void)
{
    uint8_t frame[64];
    size_t len = 0u;
    aa_rfcomm_frame decoded;
    size_t used = 0u;

    check("fcs residue",
          aa_rfcomm_encode(0u, true, AA_RFCOMM_SABM, true, NULL, 0u, frame, sizeof frame, &len) ==
                  AA_RFCOMM_OK &&
              aa_rfcomm_fcs_ok(frame, len));

    check("fcs of empty input", aa_rfcomm_fcs(NULL, 0u) == 0xFFu);

    frame[len - 1u] ^= 0x55u;
    check("fcs rejects corruption",
          !aa_rfcomm_fcs_ok(frame, len) &&
              aa_rfcomm_decode(frame, len, &decoded, &used) == AA_RFCOMM_ERR_FCS);
    frame[len - 1u] ^= 0x55u;
    check("fcs accepts the repaired frame", aa_rfcomm_fcs_ok(frame, len));
}

static void test_length_forms(void)
{
    uint8_t info[AA_RFCOMM_MAX_INFO];
    uint8_t frame[AA_RFCOMM_MAX_FRAME];
    aa_rfcomm_frame decoded;
    size_t used = 0u;

    for (size_t i = 0u; i < sizeof info; i++)
        info[i] = (uint8_t)(i & 0xFFu);

    check("short length is one octet",
          aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, false, info, 127u, frame, sizeof frame,
                           &used) == AA_RFCOMM_OK &&
              frame[2] == (uint8_t)((127u << 1) | 1u) && used == 3u + 127u + 1u);

    check("128 bytes needs two octets",
          aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, false, info, 128u, frame, sizeof frame,
                           &used) == AA_RFCOMM_OK &&
              frame[2] == 0x00u && frame[3] == 0x03u);

    check("two-octet roundtrip",
          aa_rfcomm_decode(frame, used, &decoded, &used) == AA_RFCOMM_OK &&
              decoded.info_len == 128u && memcmp(decoded.info, info, 128u) == 0);

    check("max info accepted",
          aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, false, info, sizeof info, frame, sizeof frame,
                           &used) == AA_RFCOMM_OK);
    check("over max refused",
          aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, false, info, AA_RFCOMM_MAX_INFO + 1u, frame,
                           sizeof frame, &used) == AA_RFCOMM_ERR_LENGTH);

    {
        uint8_t tiny[4];
        size_t tiny_len = 0u;

        check("buffer refused",
              aa_rfcomm_encode(8u, true, AA_RFCOMM_UIH, false, info, 8u, tiny, sizeof tiny,
                               &tiny_len) == AA_RFCOMM_ERR_BUFFER);
    }
}

static void test_pn(void)
{
    uint8_t info[16];
    size_t info_len = hex_to_bytes("83 08 F0 00 00 03 DE 00 07", info, sizeof info);
    aa_rfcomm_pn pn;
    uint8_t answer[16];
    size_t answer_len = 0u;

    check("pn parse", aa_rfcomm_pn_parse(info, info_len, &pn) == AA_RFCOMM_OK);
    check("pn dlci plain", pn.dlci == 8u && !pn.address_form);
    check("pn flow credit", pn.flow == 0xF0u && pn.credits == 7u);
    check("pn mtu big endian", pn.mtu == 990u && pn.mtu_big_endian);

    /* Same channel, address-form DLCI octet (dlci << 2 | 1). */
    info[1] = 0x21u;
    check("pn dlci address form", aa_rfcomm_pn_parse(info, info_len, &pn) == AA_RFCOMM_OK &&
                                      pn.dlci == 8u && pn.address_form);

    /* Little-endian MTU, as the Linux kernel writes it. */
    info_len = hex_to_bytes("83 08 F0 00 00 DE 03 00 07", info, sizeof info);
    check("pn mtu little endian", aa_rfcomm_pn_parse(info, info_len, &pn) == AA_RFCOMM_OK &&
                                      pn.mtu == 990u && !pn.mtu_big_endian);

    check("pn too short", aa_rfcomm_pn_parse(info, 4u, &pn) == AA_RFCOMM_ERR_LENGTH);

    info_len = hex_to_bytes("83 08 F0 00 00 03 DE 00 07", info, sizeof info);
    check("pn parse again", aa_rfcomm_pn_parse(info, info_len, &pn) == AA_RFCOMM_OK);
    check("pn reply clears C/R",
          aa_rfcomm_pn_reply(&pn, 990u, 7u, false, answer, sizeof answer, &answer_len) ==
                  AA_RFCOMM_OK &&
              answer_len == 9u && answer[0] == 0x81u && answer[2] == 0xF0u &&
              answer[5] == 0x03u && answer[6] == 0xDEu && answer[8] == 7u);
    check("pn reply keeps C/R when asked",
          aa_rfcomm_pn_reply(&pn, 990u, 7u, true, answer, sizeof answer, &answer_len) ==
                  AA_RFCOMM_OK &&
              answer[0] == 0x83u);
}

/* Feed raw bytes and append whatever the server answers to the trace. */
static void feed_raw(aa_rfcomm_server *srv, const uint8_t *data, size_t len, uint8_t *trace,
                     size_t trace_cap, size_t *trace_len, aa_rfcomm_stream *app)
{
    uint8_t reply[512];
    size_t reply_len = 0u;

    if (aa_rfcomm_server_consume(srv, data, len, reply, sizeof reply, &reply_len, app) !=
        AA_RFCOMM_OK) {
        check("consume ok", false);
        return;
    }
    check("reply fits the trace", *trace_len + reply_len <= trace_cap);
    memcpy(trace + *trace_len, reply, reply_len);
    *trace_len += reply_len;
}

static void send_frame(aa_rfcomm_server *srv, uint8_t dlci, bool command, uint8_t type, bool pf,
                       const uint8_t *info, size_t info_len, uint8_t *trace, size_t trace_cap,
                       size_t *trace_len, aa_rfcomm_stream *app)
{
    uint8_t frame[AA_RFCOMM_MAX_FRAME];
    const size_t frame_len = encode_frame(dlci, command, type, pf, info, info_len, frame,
                                          sizeof frame);

    check("frame encoded", frame_len != 0u);
    if (frame_len == 0u)
        return;
    feed_raw(srv, frame, frame_len, trace, trace_cap, trace_len, app);
}

/* The whole handshake a phone performs before WPP starts. */
static void handshake(aa_rfcomm_server *srv, uint8_t *trace, size_t trace_cap, size_t *trace_len)
{
    uint8_t pn_info[16];
    const size_t pn_len = hex_to_bytes("83 08 F0 00 00 03 DE 00 07", pn_info, sizeof pn_info);
    aa_rfcomm_stream app;
    uint8_t app_buf[256];

    app.data = app_buf;
    app.cap = sizeof app_buf;
    app.len = 0u;
    app.frames = 0u;
    *trace_len = 0u;

    send_frame(srv, 0u, true, AA_RFCOMM_SABM, true, NULL, 0u, trace, trace_cap, trace_len, &app);
    send_frame(srv, 0u, true, AA_RFCOMM_UIH, false, pn_info, pn_len, trace, trace_cap, trace_len,
               &app);
    send_frame(srv, 8u, true, AA_RFCOMM_SABM, true, NULL, 0u, trace, trace_cap, trace_len, &app);
    send_frame(srv, 0u, true, AA_RFCOMM_UIH, false, (const uint8_t *)"\xE3\x21\x8D", 3u, trace,
               trace_cap, trace_len, &app);
}

static void test_handshake(void)
{
    aa_rfcomm_server srv;
    uint8_t trace[512];
    size_t trace_len = 0u;
    aa_rfcomm_frame frame;
    size_t used = 0u;
    size_t pos = 0u;

    aa_rfcomm_server_reset(&srv, 8u);
    check("starts closed", srv.state == AA_RFCOMM_CLOSED);

    handshake(&srv, trace, sizeof trace, &trace_len);
    check("handshake produced replies", trace_len > 0u);
    check("handshake reached open", srv.state == AA_RFCOMM_OPEN);
    check("msc seen", srv.msc_seen && srv.v24 == 0x8Du);
    check("peer mtu adopted", srv.peer.mtu == 990u && srv.credit_mode);
    check("no errors during a clean handshake", srv.errors == 0u && srv.dropped_fcs == 0u);

    /* First reply: UA on DLCI 0 with F set. */
    check("ua after sabm",
          aa_rfcomm_decode(trace + pos, trace_len - pos, &frame, &used) == AA_RFCOMM_OK &&
              frame.dlci == 0u && frame.type == AA_RFCOMM_UA && frame.pf && used == 4u);
    pos += used;

    /* Second reply: the PN answer. */
    check("pn answered",
          aa_rfcomm_decode(trace + pos, trace_len - pos, &frame, &used) == AA_RFCOMM_OK &&
              frame.dlci == 0u && frame.type == AA_RFCOMM_UIH && frame.info_len == 9u &&
              frame.info[0] == 0x81u);
    pos += used;

    check("ua after sabm 8",
          aa_rfcomm_decode(trace + pos, trace_len - pos, &frame, &used) == AA_RFCOMM_OK &&
              frame.dlci == 8u && frame.type == AA_RFCOMM_UA);
    pos += used;

    check("msc answered",
          aa_rfcomm_decode(trace + pos, trace_len - pos, &frame, &used) == AA_RFCOMM_OK &&
              frame.type == AA_RFCOMM_UIH && frame.info_len == 3u && frame.info[0] == 0xE1u);
    pos += used;

    check("every reply parsed", pos == trace_len);
}

static void test_byte_at_a_time(void)
{
    aa_rfcomm_server whole;
    aa_rfcomm_server chunked;
    uint8_t big_trace[512];
    uint8_t small_trace[512];
    size_t big_len = 0u;
    size_t small_len = 0u;
    uint8_t reply[256];
    size_t reply_len = 0u;

    aa_rfcomm_server_reset(&whole, 8u);
    handshake(&whole, big_trace, sizeof big_trace, &big_len);

    aa_rfcomm_server_reset(&chunked, 8u);
    small_len = 0u;
    {
        static const uint8_t stream[] = {0x03u, 0x3Fu, 0x01u, 0x1Cu};

        for (size_t i = 0u; i < sizeof stream; i++) {
            reply_len = 0u;
            check("single byte consumed",
                  aa_rfcomm_server_consume(&chunked, stream + i, 1u, reply, sizeof reply,
                                           &reply_len, NULL) == AA_RFCOMM_OK);
            if (reply_len != 0u) {
                memcpy(small_trace + small_len, reply, reply_len);
                small_len += reply_len;
            }
        }
    }

    check("chunked sabm answers the same",
          small_len == 4u && memcmp(small_trace, big_trace, 4u) == 0);
}

static void test_data_and_credits(void)
{
    aa_rfcomm_server srv;
    uint8_t reply[512];
    uint8_t frame[64];
    size_t reply_len = 0u;
    size_t frame_len = 0u;
    size_t pn_len;
    aa_rfcomm_stream app;
    uint8_t app_buf[64];
    uint8_t pn_info[16];

    aa_rfcomm_server_reset(&srv, 8u);
    app.data = app_buf;
    app.cap = sizeof app_buf;

    (void)feed_hex(&srv, "03 3F 01 1C", reply, sizeof reply, &app);

    pn_len = hex_to_bytes("83 08 F0 00 00 03 DE 00 04", pn_info, sizeof pn_info);
    frame_len = encode_frame(0u, true, AA_RFCOMM_UIH, false, pn_info, pn_len, frame, sizeof frame);
    check("pn frame built", frame_len != 0u);
    check("pn consumed",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   &app) == AA_RFCOMM_OK);

    frame_len = encode_frame(8u, true, AA_RFCOMM_SABM, true, NULL, 0u, frame, sizeof frame);
    check("dlci open",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   &app) == AA_RFCOMM_OK &&
              srv.state == AA_RFCOMM_OPEN);

    /* Credit 4 from the peer, then three bytes of WPP payload. */
    {
        static const uint8_t payload[] = {0x04u, 0x00u, 0x0Cu, 0x00u, 0x01u};

        frame_len = encode_frame(8u, true, AA_RFCOMM_UIH, false, payload, sizeof payload, frame,
                                 sizeof frame);
        check("data accepted",
              aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                       &app) == AA_RFCOMM_OK &&
                  app.len == 4u && app.frames == 1u && memcmp(app.data, payload + 1u, 4u) == 0);
    }
    check("peer credit recorded", srv.peer_credits_left == 4u);
    check("our credit consumed",
          srv.credits_left == (uint8_t)(AA_RFCOMM_DEFAULT_CREDITS - 1u));

    /* Writing to the phone: credit octet first, then the bytes. */
    {
        uint8_t out[64];
        size_t out_len = 0u;
        aa_rfcomm_frame decoded;
        size_t used = 0u;

        check("send works",
              aa_rfcomm_server_send(&srv, (const uint8_t *)"HI", 2u, false, out, sizeof out,
                                    &out_len) == AA_RFCOMM_OK &&
                  aa_rfcomm_decode(out, out_len, &decoded, &used) == AA_RFCOMM_OK &&
                  decoded.dlci == 8u && decoded.info_len == 3u &&
                  decoded.info[0] == (uint8_t)AA_RFCOMM_DEFAULT_CREDITS && decoded.info[1] == 'H');
        check("peer credit spent", srv.peer_credits_left == 3u);
    }

    /* A DISC closes the data channel but keeps the multiplexer. */
    frame_len = encode_frame(8u, true, AA_RFCOMM_DISC, true, NULL, 0u, frame, sizeof frame);
    check("disc answered",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   &app) == AA_RFCOMM_OK &&
              srv.state == AA_RFCOMM_MUX && !srv.msc_seen);
}

static void test_refusals(void)
{
    aa_rfcomm_server srv;
    uint8_t reply[256];
    uint8_t frame[64];
    size_t reply_len = 0u;
    size_t frame_len = 0u;
    aa_rfcomm_frame decoded;
    size_t used = 0u;

    aa_rfcomm_server_reset(&srv, 8u);

    /* Data channel before the multiplexer exists: DM, not silence. */
    frame_len = encode_frame(8u, true, AA_RFCOMM_SABM, true, NULL, 0u, frame, sizeof frame);
    check("early sabm refused",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   NULL) == AA_RFCOMM_OK &&
              aa_rfcomm_decode(reply, reply_len, &decoded, &used) == AA_RFCOMM_OK &&
              decoded.type == AA_RFCOMM_DM && srv.state == AA_RFCOMM_CLOSED);

    /* A channel we never advertised. */
    (void)feed_hex(&srv, "03 3F 01 1C", reply, sizeof reply, NULL);
    frame_len = encode_frame(5u, true, AA_RFCOMM_SABM, true, NULL, 0u, frame, sizeof frame);
    check("foreign dlci refused",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   NULL) == AA_RFCOMM_OK &&
              aa_rfcomm_decode(reply, reply_len, &decoded, &used) == AA_RFCOMM_OK &&
              decoded.type == AA_RFCOMM_DM && srv.state == AA_RFCOMM_MUX);

    /* RPN is not needed by this profile: answered as unsupported. */
    frame_len = encode_frame(0u, true, AA_RFCOMM_UIH, false, (const uint8_t *)"\x93\x21\x00",
                             3u, frame, sizeof frame);
    check("rpn answered as nsc",
          aa_rfcomm_server_consume(&srv, frame, frame_len, reply, sizeof reply, &reply_len,
                                   NULL) == AA_RFCOMM_OK &&
              aa_rfcomm_decode(reply, reply_len, &decoded, &used) == AA_RFCOMM_OK &&
              decoded.info_len == 2u && decoded.info[0] == 0x11u && srv.ignored == 2u);

    /* Garbage before a real frame: resynchronise instead of stalling. */
    {
        static const uint8_t noise[] = {0xFFu, 0xFFu, 0x00u, 0x03u, 0x3Fu, 0x01u, 0x1Cu};
        size_t pos = 0u;
        bool saw_ua = false;

        reply_len = 0u;
        check("noise tolerated",
              aa_rfcomm_server_consume(&srv, noise, sizeof noise, reply, sizeof reply, &reply_len,
                                       NULL) == AA_RFCOMM_OK);
        while (pos < reply_len) {
            if (aa_rfcomm_decode(reply + pos, reply_len - pos, &decoded, &used) != AA_RFCOMM_OK)
                break;
            if (decoded.type == AA_RFCOMM_UA)
                saw_ua = true;
            pos += used;
        }
        check("frame after noise answered", saw_ua && srv.resyncs > 0u);
    }
}

static void test_states_and_names(void)
{
    aa_rfcomm_server srv;
    uint8_t out[32];
    size_t out_len = 0u;

    aa_rfcomm_server_reset(&srv, 8u);
    check("send refused while closed",
          aa_rfcomm_server_send(&srv, (const uint8_t *)"x", 1u, false, out, sizeof out,
                                &out_len) == AA_RFCOMM_ERR_STATE);
    check("name of closed", strcmp(aa_rfcomm_state_name(AA_RFCOMM_CLOSED), "closed") == 0);
    check("name of open", strcmp(aa_rfcomm_state_name(AA_RFCOMM_OPEN), "open") == 0);
    check("status name", strcmp(aa_rfcomm_status_name(AA_RFCOMM_ERR_FCS), "fcs") == 0);
    check("null server is harmless", aa_rfcomm_server_credits(NULL) == 0u);
    aa_rfcomm_server_reset(NULL, 8u);
}

int main(void)
{
    test_known_frames();
    test_fcs();
    test_length_forms();
    test_pn();
    test_handshake();
    test_byte_at_a_time();
    test_data_and_credits();
    test_refusals();
    test_states_and_names();

    if (g_failures != 0) {
        fprintf(stderr, "aa_rfcomm: %d check(s) failed\n", g_failures);
        return 1;
    }

    printf("aa_rfcomm: all checks passed\n");
    return 0;
}
