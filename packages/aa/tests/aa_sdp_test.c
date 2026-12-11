/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Standalone tests for the SDP record and responder: the data element encodings
 * pinned against real records, the record contents a phone reads the RFCOMM
 * channel out of, and the three request kinds it can send.  No Bluetooth stack
 * is involved.
 */
#include <stdio.h>
#include <string.h>

#include "../src/aa_sdp.h"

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

static bool contains(const uint8_t *hay, size_t hay_len, const char *needle_hex)
{
    uint8_t needle[64];
    const size_t needle_len = hex_to_bytes(needle_hex, needle, sizeof needle);

    if (needle_len == 0u || hay_len < needle_len)
        return false;
    for (size_t i = 0u; i + needle_len <= hay_len; i++) {
        if (memcmp(hay + i, needle, needle_len) == 0)
            return true;
    }
    return false;
}

static void test_uuid_and_record(void)
{
    uint8_t uuid[AA_SDP_UUID_AA_LEN];
    aa_sdp_record record;
    uint8_t out[AA_SDP_MAX_RECORD];
    size_t len = 0u;

    aa_sdp_uuid_aa(uuid);
    check("aa uuid",
          contains(uuid, sizeof uuid, "4D E1 7A 00 52 CB 11 E6 BD F4 08 00 20 0C 9A 66"));

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 8u;
    check("record builds",
          aa_sdp_build_aa_record(&record, out, sizeof out, &len) == AA_SDP_OK && len > 60u);

    check("record is a sequence", out[0] == 0x35u);
    check("sequence length matches", (size_t)out[1] + 2u == len);
    check("record handle attribute", contains(out, len, "09 00 00 0A 00 01 00 00"));

    /* ServiceClassIDList carries the AA UUID; the profile descriptor list does
     * too, with the profile version behind it. */
    check("class id list", contains(out, len, "09 00 01 35 11 1C 4D E1 7A 00"));
    check("profile descriptor list", contains(out, len, "09 00 09 35 16 35 14 1C 4D E1 7A 00"));

    /* ProtocolDescriptorList: L2CAP PSM 3, then RFCOMM on our channel. */
    check("protocol descriptor list",
          contains(out, len, "09 00 04 35 0F 35 06 19 01 00 09 00 03 35 05 19 00 03 08 08"));

    check("browse group", contains(out, len, "09 00 05 35 03 19 10 02"));
    check("language base", contains(out, len, "09 00 06 35 09 09 65 6E 09 00 6A 09 01 00"));
    check("service name",
          contains(out, len, "09 01 00 25 0C 41 6E 64 72 6F 69 64 20 41 75 74 6F"));

    record.channel = 9u;
    check("channel is honoured",
          aa_sdp_build_aa_record(&record, out, sizeof out, &len) == AA_SDP_OK &&
              contains(out, len, "35 05 19 00 03 08 09"));

    {
        uint8_t small[8];

        record.channel = 8u;
        check("record refuses a small buffer",
              aa_sdp_build_aa_record(&record, small, sizeof small, &len) == AA_SDP_ERR_BUFFER);
        check("record refuses nulls",
              aa_sdp_build_aa_record(NULL, small, sizeof small, &len) == AA_SDP_ERR_ARGUMENT);
    }
}

static void test_search_request(void)
{
    uint8_t request[128];
    uint8_t out[AA_SDP_MAX_PDU];
    size_t request_len;
    size_t out_len = 0u;
    aa_sdp_record record;
    aa_sdp_pdu pdu;

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 8u;

    request_len = hex_to_bytes(
        "02 00 02 00 16 35 11 1C 4D E1 7A 00 52 CB 11 E6 BD F4 08 00 20 0C 9A 66 01 00 00",
        request, sizeof request);

    check("request parses", aa_sdp_parse_pdu(request, request_len, &pdu) == AA_SDP_OK &&
                                pdu.id == AA_SDP_PDU_SERVICE_SEARCH_REQUEST &&
                                pdu.transaction == 2u && pdu.params_len == 0x16u);

    check("search answered",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK);
    check("search response header", out[0] == 0x03u && out[1] == 0x00u && out[2] == 0x02u);
    check("search response found one",
          contains(out, out_len, "03 00 02 00 09 00 01 00 01 00 01 00 00 00"));

    /* A search for something else is answered, not refused. */
    request[7] = 0x4Eu;
    check("foreign uuid gives an empty answer",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              contains(out, out_len, "03 00 02 00 05 00 00 00 00 00"));

    check("short pdu refused", aa_sdp_parse_pdu(request, 3u, &pdu) == AA_SDP_ERR_LENGTH);
    check("truncated pdu refused", aa_sdp_parse_pdu(request, 8u, &pdu) == AA_SDP_ERR_LENGTH);
}

static void test_search_attribute_request(void)
{
    uint8_t request[128];
    uint8_t out[AA_SDP_MAX_PDU];
    size_t request_len;
    size_t out_len = 0u;
    size_t header_len;
    aa_sdp_record record;
    aa_sdp_pdu pdu;

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 8u;

    request_len = hex_to_bytes(
        "06 00 01 00 1B 35 11 1C 4D E1 7A 00 52 CB 11 E6 BD F4 08 00 20 0C 9A 66 FF FF 35 03 09 01 "
        "00 00",
        request, sizeof request);

    check("search attribute request parses",
          aa_sdp_parse_pdu(request, request_len, &pdu) == AA_SDP_OK &&
              pdu.id == AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_REQUEST && pdu.params_len == 0x1Bu);

    check("search attribute answered",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK);

    header_len = 5u + (size_t)(((size_t)out[3] << 8) | (size_t)out[4]);
    check("response is complete", header_len == out_len);
    check("response id and transaction", out[0] == 0x07u && out[1] == 0x00u && out[2] == 0x01u);
    check("nested attribute list", out[5] == 0x35u && out[7] == 0x35u);
    check("record inside the nesting", contains(out, out_len, "09 00 00 0A 00 01"));
    check("continuation state empty", out[out_len - 1u] == 0x00u);

    /* The same request for another UUID: an empty list of lists. */
    request[7] = 0x4Eu;
    check("foreign uuid gives an empty list",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              out[0] == 0x07u && out[5] == 0x35u && out[6] == 0x00u && out[7] == 0x00u);
}

static void test_attribute_request(void)
{
    uint8_t request[128];
    uint8_t out[AA_SDP_MAX_PDU];
    size_t request_len;
    size_t out_len = 0u;
    aa_sdp_record record;

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 8u;

    request_len =
        hex_to_bytes("04 00 03 00 0C 00 01 00 00 FF FF 35 03 09 01 00 00", request, sizeof request);
    check("attribute request answered",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              out[0] == 0x05u && out[5] == 0x35u);

    /* An unknown record handle is an error response, not an empty answer. */
    request[8] = 0x01u;
    check("wrong handle is an error",
          aa_sdp_respond(request, request_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              out[0] == AA_SDP_PDU_ERROR_RESPONSE && out[5] == 0x00u && out[6] == 0x02u);
}

static void test_hfp_ag_record(void)
{
    aa_sdp_record record;
    uint8_t out[AA_SDP_MAX_RECORD];
    size_t len = 0u;

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 3u;
    check("HFP AG record builds",
          aa_sdp_build_hfp_ag_record(&record, out, sizeof out, &len) == AA_SDP_OK && len > 40u);
    check("HFP AG outer sequence", out[0] == 0x35u && (size_t)out[1] + 2u == len);
    check("HFP AG service class UUID16",
          contains(out, len, "09 00 01 35 03 19 11 1F"));
    check("HFP AG protocol list channel 3",
          contains(out, len, "09 00 04 35 0C 35 03 19 01 00 35 05 19 00 03 08 03"));
    check("HFP AG public browse root", contains(out, len, "09 00 05 35 03 19 10 02"));
    check("HFP profile descriptor HF v1.8",
          contains(out, len, "09 00 09 35 08 35 06 19 11 1E 09 01 08"));
    check("HFP AG service name",
          contains(out, len,
                   "09 01 00 25 17 41 6E 64 72 6F 69 64 20 41 75 74 6F 20 "
                   "48 61 6E 64 73 2D 46 72 65 65"));

    record.channel = 7u;
    check("HFP AG channel follows input",
          aa_sdp_build_hfp_ag_record(&record, out, sizeof out, &len) == AA_SDP_OK &&
              contains(out, len, "19 00 03 08 07"));
    record.channel = 0u;
    check("HFP AG refuses channel zero",
          aa_sdp_build_hfp_ag_record(&record, out, sizeof out, &len) == AA_SDP_ERR_ARGUMENT);
    record.channel = 31u;
    check("HFP AG refuses out-of-range channel",
          aa_sdp_build_hfp_ag_record(&record, out, sizeof out, &len) == AA_SDP_ERR_ARGUMENT);
    record.channel = 3u;
    {
        uint8_t small[8];
        check("HFP AG refuses small buffer",
              aa_sdp_build_hfp_ag_record(&record, small, sizeof small, &len) == AA_SDP_ERR_BUFFER);
        check("HFP AG refuses null arguments",
              aa_sdp_build_hfp_ag_record(NULL, out, sizeof out, &len) == AA_SDP_ERR_ARGUMENT);
    }
}

static void test_refusals(void)
{
    uint8_t out[64];
    size_t out_len = 0u;
    aa_sdp_record record;
    uint8_t unknown[8];
    uint8_t broken[8];
    const size_t unknown_len = hex_to_bytes("09 00 04 00 00", unknown, sizeof unknown);
    /* Declares twelve parameter octets but carries none. */
    const size_t broken_len = hex_to_bytes("06 00 01 00 0C", broken, sizeof broken);

    record.handle = AA_SDP_HANDLE_DEFAULT;
    record.channel = 8u;

    check("unknown pdu is an error response",
          aa_sdp_respond(unknown, unknown_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              out[0] == AA_SDP_PDU_ERROR_RESPONSE && out[5] == 0x00u && out[6] == 0x03u);

    check("broken length is an error response",
          aa_sdp_respond(broken, broken_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
              out[0] == AA_SDP_PDU_ERROR_RESPONSE);

    /* A search whose pattern is not a sequence. */
    {
        uint8_t bad[16];
        const size_t bad_len = hex_to_bytes("02 00 05 00 05 09 01 00 01 00", bad, sizeof bad);

        check("pattern must be a sequence",
              aa_sdp_respond(bad, bad_len, &record, out, sizeof out, &out_len) == AA_SDP_OK &&
                  out[0] == AA_SDP_PDU_ERROR_RESPONSE);
    }

    check("status names", strcmp(aa_sdp_status_name(AA_SDP_ERR_SYNTAX), "syntax") == 0);
    check("nulls refused",
          aa_sdp_respond(NULL, 0u, &record, out, sizeof out, &out_len) == AA_SDP_ERR_ARGUMENT);
}

int main(void)
{
    test_uuid_and_record();
    test_search_request();
    test_search_attribute_request();
    test_attribute_request();
    test_hfp_ag_record();
    test_refusals();

    if (g_failures != 0) {
        fprintf(stderr, "aa_sdp: %d check(s) failed\n", g_failures);
        return 1;
    }

    printf("aa_sdp: all checks passed\n");
    return 0;
}
