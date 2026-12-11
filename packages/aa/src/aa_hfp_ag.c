/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_hfp_ag.h"

#include <stdio.h>
#include <string.h>

#define HFP_AG_BRSF_PREFIX "AT+BRSF="
#define HFP_AG_CMER_PREFIX "AT+CMER="
#define HFP_AG_CIND_TEST "AT+CIND=?"
#define HFP_AG_CIND_READ "AT+CIND?"
#define HFP_AG_OK_REPLY "\r\nOK\r\n"
#define HFP_AG_ERROR_REPLY "\r\nERROR\r\n"
#define HFP_AG_CIND_CAPS_REPLY \
    "\r\n+CIND: (\"service\",(0,1)),(\"call\",(0,1))," \
    "(\"callsetup\",(0-3)),(\"callheld\",(0-2))," \
    "(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))" \
    "\r\n\r\nOK\r\n"
#define HFP_AG_CIND_VALUES_REPLY "\r\n+CIND: 1,0,0,0,5,0,5\r\n\r\nOK\r\n"

static bool prefix_is(const char *text, const char *prefix)
{
    const size_t n = strlen(prefix);
    return strncmp(text, prefix, n) == 0;
}

static bool parse_u32(const char *text, uint32_t *value)
{
    uint32_t parsed = 0u;
    const char *p = text;

    if (p == NULL || value == NULL || *p == '\0')
        return false;
    while (*p != '\0') {
        uint32_t digit;
        if (*p < '0' || *p > '9')
            return false;
        digit = (uint32_t)(*p - '0');
        if (parsed > (UINT32_MAX - digit) / 10u)
            return false;
        parsed = parsed * 10u + digit;
        p++;
    }
    *value = parsed;
    return true;
}

static bool parse_cmer(const char *text)
{
    uint32_t values[5];
    size_t count = 0u;
    const char *p = text;

    while (*p != '\0') {
        uint32_t parsed = 0u;
        if (count >= sizeof values / sizeof values[0] || *p < '0' || *p > '9')
            return false;
        do {
            uint32_t digit = (uint32_t)(*p - '0');
            if (parsed > (UINT32_MAX - digit) / 10u)
                return false;
            parsed = parsed * 10u + digit;
            p++;
        } while (*p >= '0' && *p <= '9');
        values[count++] = parsed;
        if (*p == '\0')
            break;
        if (*p != ',')
            return false;
        p++;
        if (*p == '\0')
            return false;
    }
    return (count == 4u || count == 5u) && values[0] == 3u && values[1] == 0u &&
           values[2] == 0u && values[3] <= 1u && (count == 4u || values[4] <= 1u);
}

static bool build_response(aa_hfp_ag *next, const char *line, char *response,
                           size_t response_cap, size_t *response_len)
{
    int n = 0;
    uint32_t features;

    if (next == NULL || line == NULL || response == NULL || response_len == NULL)
        return false;
    *response_len = 0u;
    if (next->line_overflow) {
        memcpy(response, HFP_AG_ERROR_REPLY, sizeof HFP_AG_ERROR_REPLY - 1u);
        *response_len = sizeof HFP_AG_ERROR_REPLY - 1u;
        next->malformed++;
        next->commands++;
        return true;
    }
    if (strcmp(line, "AT") == 0) {
        memcpy(response, HFP_AG_OK_REPLY, sizeof HFP_AG_OK_REPLY - 1u);
        *response_len = sizeof HFP_AG_OK_REPLY - 1u;
    } else if (prefix_is(line, HFP_AG_BRSF_PREFIX) &&
               parse_u32(line + sizeof HFP_AG_BRSF_PREFIX - 1u, &features)) {
        n = snprintf(response, response_cap, "\r\n+BRSF: 0\r\n\r\nOK\r\n");
        if (n < 0 || (size_t)n >= response_cap)
            return false;
        *response_len = (size_t)n;
        next->hf_features = features;
        next->brsf_seen = true;
    } else if (strcmp(line, HFP_AG_CIND_TEST) == 0) {
        const size_t len = sizeof HFP_AG_CIND_CAPS_REPLY - 1u;
        if (len > response_cap)
            return false;
        memcpy(response, HFP_AG_CIND_CAPS_REPLY, len);
        *response_len = len;
        next->cind_test_seen = true;
    } else if (strcmp(line, HFP_AG_CIND_READ) == 0) {
        const size_t len = sizeof HFP_AG_CIND_VALUES_REPLY - 1u;
        if (len > response_cap)
            return false;
        memcpy(response, HFP_AG_CIND_VALUES_REPLY, len);
        *response_len = len;
        next->cind_read_seen = true;
    } else if (prefix_is(line, HFP_AG_CMER_PREFIX) &&
               parse_cmer(line + sizeof HFP_AG_CMER_PREFIX - 1u)) {
        memcpy(response, HFP_AG_OK_REPLY, sizeof HFP_AG_OK_REPLY - 1u);
        *response_len = sizeof HFP_AG_OK_REPLY - 1u;
        next->cmer_seen = true;
    } else if (prefix_is(line, "AT+CCWA=") || prefix_is(line, "AT+CLIP=") ||
               prefix_is(line, "AT+CMEE=") || prefix_is(line, "AT+NREC=") ||
               prefix_is(line, "AT+VGS=") || prefix_is(line, "AT+VGM=") ||
               prefix_is(line, "AT+BIA=")) {
        /* These are configuration/reporting toggles; this prototype does not
         * create call state or open an audio link. */
        memcpy(response, HFP_AG_OK_REPLY, sizeof HFP_AG_OK_REPLY - 1u);
        *response_len = sizeof HFP_AG_OK_REPLY - 1u;
    } else {
        memcpy(response, HFP_AG_ERROR_REPLY, sizeof HFP_AG_ERROR_REPLY - 1u);
        *response_len = sizeof HFP_AG_ERROR_REPLY - 1u;
        next->malformed++;
    }

    next->commands++;
    if (next->brsf_seen && next->cind_test_seen && next->cind_read_seen && next->cmer_seen)
        next->state = AA_HFP_AG_SLC_READY;
    return true;
}

void aa_hfp_ag_reset(aa_hfp_ag *ag)
{
    if (ag == NULL)
        return;
    memset(ag, 0, sizeof *ag);
}

static aa_hfp_ag_status emit_pending(aa_hfp_ag *ag, uint8_t *output, size_t output_cap,
                                     size_t *output_len)
{
    char line[AA_HFP_AG_LINE_CAP + 1u];
    char response[AA_HFP_AG_RESPONSE_CAP];
    size_t response_len = 0u;
    aa_hfp_ag next;

    if (!ag->line_ready)
        return AA_HFP_AG_OK;
    if (ag->line_overflow) {
        line[0] = '\0';
    } else {
        memcpy(line, ag->line, ag->line_len);
        line[ag->line_len] = '\0';
    }
    next = *ag;
    if (!build_response(&next, line, response, sizeof response, &response_len))
        return AA_HFP_AG_ERR_ARGUMENT;
    if (response_len > output_cap - *output_len)
        return AA_HFP_AG_OUTPUT_FULL;
    if (response_len > 0u)
        memcpy(output + *output_len, response, response_len);
    *output_len += response_len;
    next.line_len = 0u;
    next.line_ready = false;
    next.line_overflow = false;
    *ag = next;
    return AA_HFP_AG_OK;
}

aa_hfp_ag_status aa_hfp_ag_feed(aa_hfp_ag *ag, const uint8_t *input, size_t input_len,
                                size_t *input_consumed, uint8_t *output, size_t output_cap,
                                size_t *output_len)
{
    size_t i = 0u;
    aa_hfp_ag_status status;

    if (ag == NULL || input_consumed == NULL || output_len == NULL ||
        (input_len != 0u && input == NULL) || (output_cap != 0u && output == NULL))
        return AA_HFP_AG_ERR_ARGUMENT;
    *input_consumed = 0u;
    *output_len = 0u;

    status = emit_pending(ag, output, output_cap, output_len);
    if (status != AA_HFP_AG_OK)
        return status;

    while (i < input_len) {
        const uint8_t byte = input[i++];
        *input_consumed = i;
        if (byte == '\n')
            continue;
        if (byte == '\r') {
            if (ag->line_len == 0u && !ag->line_overflow)
                continue;
            ag->line_ready = true;
            status = emit_pending(ag, output, output_cap, output_len);
            if (status != AA_HFP_AG_OK)
                return status;
            continue;
        }
        if (byte == 0u || ag->line_len >= AA_HFP_AG_LINE_CAP) {
            ag->line_overflow = true;
            ag->line_len = 0u;
            continue;
        }
        if (!ag->line_overflow)
            ag->line[ag->line_len++] = byte;
    }
    return ag->line_len != 0u || ag->line_overflow ? AA_HFP_AG_NEED_MORE : AA_HFP_AG_OK;
}

aa_hfp_ag_state aa_hfp_ag_state_get(const aa_hfp_ag *ag)
{
    return ag == NULL ? AA_HFP_AG_SLC_IDLE : ag->state;
}

bool aa_hfp_ag_slc_ready(const aa_hfp_ag *ag)
{
    return ag != NULL && ag->state == AA_HFP_AG_SLC_READY;
}
