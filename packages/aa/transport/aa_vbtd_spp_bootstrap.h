/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-testable coordinator between VBTD SPP FIFO records and the WPP 4.1
 * bootstrap state machine. It performs no file, socket, FIFO, or D-Bus I/O.
 */
#ifndef AA_VBTD_SPP_BOOTSTRAP_H
#define AA_VBTD_SPP_BOOTSTRAP_H

#include <stddef.h>
#include <stdint.h>

#include "../src/aa_btboot.h"
#include "aa_vbtd_spp_fifo.h"
#include "aa_wpp_stream.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_VBTD_SPP_BOOTSTRAP_TX_CAP 1028u

typedef enum {
    AA_VBTD_SPP_BOOTSTRAP_OK = 0,
    AA_VBTD_SPP_BOOTSTRAP_ERR_ARGUMENT = -1,
    AA_VBTD_SPP_BOOTSTRAP_ERR_STATE = -2,
    AA_VBTD_SPP_BOOTSTRAP_ERR_BOOT = -3,
    AA_VBTD_SPP_BOOTSTRAP_ERR_STREAM = -4,
    AA_VBTD_SPP_BOOTSTRAP_ERR_TX = -5,
    AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL = -6
} aa_vbtd_spp_bootstrap_status;

typedef int (*aa_vbtd_spp_tx_frame_fn)(void *context,
                                       const uint8_t frame[AA_VBTD_SPP_BOOTSTRAP_TX_CAP]);

typedef struct {
    aa_btboot boot;
    aa_wpp_stream stream;
    aa_btboot_start start;
    aa_btboot_info info;
    uint32_t ap_channel_mhz;
    uint16_t rfcomm_channel;
    uint32_t records_received;
    uint32_t wpp_packets_received;
    uint32_t tx_frames_sent;
    uint32_t errors;
    uint16_t last_event;
    uint16_t last_arg;
    uint16_t last_channel;
    uint16_t last_rx_message_id;
    uint16_t last_tx_message_id;
    size_t last_payload_len;
    int last_result;
    int length_includes_message_id;
    int opened;
    aa_vbtd_spp_tx_frame_fn send_tx;
    void *send_context;
} aa_vbtd_spp_bootstrap;

/* Configure once from the already-validated Wi-Fi endpoint. The WPP 4.1 SPP
 * channel is supplied by the vendor ListenSPP connection event at open. */
aa_vbtd_spp_bootstrap_status aa_vbtd_spp_bootstrap_init(
    aa_vbtd_spp_bootstrap *bootstrap, const aa_btboot_start *start,
    const aa_btboot_info *info, uint32_t ap_channel_mhz,
    int length_includes_message_id, aa_vbtd_spp_tx_frame_fn send_tx,
    void *send_context);

/* Pass directly to aa_vbtd_spp_fifo_feed as its record callback. Event 0xF0
 * begins a session; event 3 carries arbitrary fragments of WPP SPP bytes. */
int aa_vbtd_spp_bootstrap_on_record(void *context, uint16_t event,
                                    uint16_t arg, uint16_t channel,
                                    const uint8_t *payload, size_t payload_len);

const char *aa_vbtd_spp_bootstrap_status_name(aa_vbtd_spp_bootstrap_status status);

#ifdef __cplusplus
}
#endif
#endif /* AA_VBTD_SPP_BOOTSTRAP_H */
