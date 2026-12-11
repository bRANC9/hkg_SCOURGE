/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/aa_hfp_ag.h"

static unsigned failures;

static void check(const char *name, bool ok)
{
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static aa_hfp_ag_status feed(aa_hfp_ag *ag, const char *input, size_t input_len,
                             uint8_t *output, size_t output_cap, size_t *consumed,
                             size_t *output_len)
{
    return aa_hfp_ag_feed(ag, (const uint8_t *)input, input_len, consumed, output,
                          output_cap, output_len);
}

static bool output_is(const uint8_t *output, size_t output_len, const char *expected)
{
    const size_t expected_len = strlen(expected);
    return output_len == expected_len && memcmp(output, expected, expected_len) == 0;
}

static void test_fragmented_and_coalesced_slc(void)
{
    aa_hfp_ag ag;
    uint8_t output[512];
    size_t consumed = 0u;
    size_t output_len = 0u;
    const char first[] = "AT+BR";
    const char rest[] = "SF=4096\rAT+CIND=?\rAT+CIND?\rAT+CMER=3,0,0,1\r";
    const char expected[] =
        "\r\n+BRSF: 0\r\n\r\nOK\r\n"
        "\r\n+CIND: (\"service\",(0,1)),(\"call\",(0,1)),"
        "(\"callsetup\",(0-3)),(\"callheld\",(0-2)),"
        "(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))"
        "\r\n\r\nOK\r\n"
        "\r\n+CIND: 1,0,0,0,5,0,5\r\n\r\nOK\r\n"
        "\r\nOK\r\n";

    aa_hfp_ag_reset(&ag);
    check("fragment first status", feed(&ag, first, sizeof first - 1u, output, sizeof output,
                                        &consumed, &output_len) == AA_HFP_AG_NEED_MORE);
    check("fragment first consumed", consumed == sizeof first - 1u && output_len == 0u);
    check("fragment rest status", feed(&ag, rest, sizeof rest - 1u, output, sizeof output,
                                       &consumed, &output_len) == AA_HFP_AG_OK);
    check("fragment rest consumed", consumed == sizeof rest - 1u);
    check("SLC output", output_is(output, output_len, expected));
    check("SLC ready", aa_hfp_ag_slc_ready(&ag) &&
                             aa_hfp_ag_state_get(&ag) == AA_HFP_AG_SLC_READY);
    check("HF features retained", ag.hf_features == 4096u);
    check("four commands", ag.commands == 4u);
}

static void test_pending_reply_and_output_capacity(void)
{
    aa_hfp_ag ag;
    uint8_t tiny[1];
    uint8_t output[32];
    size_t consumed = 0u;
    size_t output_len = 0u;

    aa_hfp_ag_reset(&ag);
    check("small output reports full",
          feed(&ag, "AT\r", 3u, tiny, sizeof tiny, &consumed, &output_len) ==
              AA_HFP_AG_OUTPUT_FULL);
    check("completed command retained", consumed == 3u && output_len == 0u && ag.line_ready);
    check("pending response flushes",
          aa_hfp_ag_feed(&ag, NULL, 0u, &consumed, output, sizeof output, &output_len) ==
              AA_HFP_AG_OK);
    check("pending response bytes", consumed == 0u && output_is(output, output_len, "\r\nOK\r\n"));
    check("pending command cleared", !ag.line_ready && ag.commands == 1u);
}

static void test_malformed_and_line_bound(void)
{
    aa_hfp_ag ag;
    uint8_t output[64];
    uint8_t overlong[AA_HFP_AG_LINE_CAP + 2u];
    size_t consumed = 0u;
    size_t output_len = 0u;
    const char malformed[] = "AT+BRSF=4294967296\rAT+CMER=1,0,0,1\rAT+NOPE\r";
    const char expected[] = "\r\nERROR\r\n\r\nERROR\r\n\r\nERROR\r\n";

    aa_hfp_ag_reset(&ag);
    check("malformed commands accepted as protocol replies",
          feed(&ag, malformed, sizeof malformed - 1u, output, sizeof output, &consumed,
               &output_len) == AA_HFP_AG_OK);
    check("malformed replies", output_is(output, output_len, expected));
    check("malformed not ready", !aa_hfp_ag_slc_ready(&ag) && ag.malformed == 3u);

    memset(overlong, 'X', sizeof overlong);
    overlong[sizeof overlong - 1u] = '\r';
    output_len = 0u;
    check("overlong line rejected with ERROR",
          aa_hfp_ag_feed(&ag, overlong, sizeof overlong, &consumed, output, sizeof output,
                         &output_len) == AA_HFP_AG_OK);
    check("overlong reply", output_is(output, output_len, "\r\nERROR\r\n"));
    check("overlong consumed and cleared", consumed == sizeof overlong && !ag.line_ready &&
                                               !ag.line_overflow);
}

static void test_argument_validation(void)
{
    aa_hfp_ag ag;
    uint8_t output[8];
    size_t consumed = 0u;
    size_t output_len = 0u;

    aa_hfp_ag_reset(&ag);
    check("null input with nonzero length rejected",
          aa_hfp_ag_feed(&ag, NULL, 1u, &consumed, output, sizeof output, &output_len) ==
              AA_HFP_AG_ERR_ARGUMENT);
    check("null context state query is idle",
          aa_hfp_ag_state_get(NULL) == AA_HFP_AG_SLC_IDLE && !aa_hfp_ag_slc_ready(NULL));
}

int main(void)
{
    test_fragmented_and_coalesced_slc();
    test_pending_reply_and_output_capacity();
    test_malformed_and_line_bound();
    test_argument_validation();
    if (failures != 0u) {
        fprintf(stderr, "%u HFP-AG test(s) failed\n", failures);
        return 1;
    }
    puts("PASS: minimal HFP-AG SLC framing and AT responses (host-only)");
    return 0;
}
