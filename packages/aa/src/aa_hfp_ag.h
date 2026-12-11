/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Minimal, transport-agnostic HFP Audio Gateway Service Level Connection core.
 * This is only an offline protocol primitive: it does not register SDP, own
 * RFCOMM/UIPC, implement calls, open SCO audio, or claim a vehicle integration.
 */
#ifndef AA_HFP_AG_H
#define AA_HFP_AG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_HFP_AG_LINE_CAP 128u
#define AA_HFP_AG_RESPONSE_CAP 256u

typedef enum {
    AA_HFP_AG_OK = 0,
    AA_HFP_AG_NEED_MORE = 1,
    AA_HFP_AG_OUTPUT_FULL = 2,
    AA_HFP_AG_ERR_ARGUMENT = -1
} aa_hfp_ag_status;

typedef enum {
    AA_HFP_AG_SLC_IDLE = 0,
    AA_HFP_AG_SLC_READY = 1
} aa_hfp_ag_state;

typedef struct {
    uint8_t line[AA_HFP_AG_LINE_CAP];
    size_t line_len;
    bool line_ready;
    bool line_overflow;
    bool brsf_seen;
    bool cind_test_seen;
    bool cind_read_seen;
    bool cmer_seen;
    aa_hfp_ag_state state;
    uint32_t hf_features;
    uint32_t commands;
    uint32_t malformed;
} aa_hfp_ag;

/* Reset a fresh SLC. The prototype advertises no optional AG features, and does
 * not imply support for telephony, codec negotiation, or SCO audio. */
void aa_hfp_ag_reset(aa_hfp_ag *ag);

/* Consume an arbitrary RFCOMM byte chunk and append AT responses. Lines end in
 * CR; LF is ignored. The function can process coalesced commands and retains a
 * completed command if output_cap is too small. In that case it returns
 * OUTPUT_FULL; call again with the unconsumed input suffix (if any), or with
 * input=NULL/input_len=0 to flush a pending response. *input_consumed reports
 * exactly how many input bytes were retained/processed. */
aa_hfp_ag_status aa_hfp_ag_feed(aa_hfp_ag *ag, const uint8_t *input, size_t input_len,
                                size_t *input_consumed, uint8_t *output, size_t output_cap,
                                size_t *output_len);

aa_hfp_ag_state aa_hfp_ag_state_get(const aa_hfp_ag *ag);
bool aa_hfp_ag_slc_ready(const aa_hfp_ag *ag);

#ifdef __cplusplus
}
#endif
#endif /* AA_HFP_AG_H */
