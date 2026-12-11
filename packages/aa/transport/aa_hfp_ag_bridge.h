/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-testable bridge from the private SPP receive-event view to the minimal
 * HFP-AG SLC core. This does not open sockets or call D-Bus/UIPC.
 */
#ifndef AA_HFP_AG_BRIDGE_H
#define AA_HFP_AG_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_spp_rx_event.h"
#include "../src/aa_hfp_ag.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*aa_hfp_ag_bridge_send_fn)(void *context, const char *peer,
                                        const uint8_t *data, size_t length);

typedef enum {
    AA_HFP_AG_BRIDGE_OK = 0,
    AA_HFP_AG_BRIDGE_IGNORED = 1,
    AA_HFP_AG_BRIDGE_ERR_ARGUMENT = -1,
    AA_HFP_AG_BRIDGE_ERR_EVENT = -2,
    AA_HFP_AG_BRIDGE_ERR_SEND = -3,
    AA_HFP_AG_BRIDGE_ERR_STATE = -4
} aa_hfp_ag_bridge_status;

typedef struct {
    aa_hfp_ag slc;
    char peer[AA_SPP_RX_PEER_TEXT_CAP];
    bool peer_valid;
    bool failed;
    uint32_t events_in;
    uint32_t events_ignored;
    uint32_t tx_frames;
    uint32_t tx_bytes;
} aa_hfp_ag_bridge;

void aa_hfp_ag_bridge_reset(aa_hfp_ag_bridge *bridge);

/* Feed one borrowed vendor SPP event. Only HFP-AG UUID payloads reach the SLC
 * parser; AA UUID payloads are intentionally ignored by this HFP-only bridge.
 * The send callback must synchronously accept the complete byte span or return
 * nonzero. A failed send makes this session terminal because the AT parser has
 * advanced.
 */
aa_hfp_ag_bridge_status aa_hfp_ag_bridge_feed_event(
    aa_hfp_ag_bridge *bridge, const void *event, size_t event_size,
    aa_hfp_ag_bridge_send_fn send, void *send_context);

bool aa_hfp_ag_bridge_slc_ready(const aa_hfp_ag_bridge *bridge);

#ifdef __cplusplus
}
#endif
#endif /* AA_HFP_AG_BRIDGE_H */
