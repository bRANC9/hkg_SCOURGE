/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Decoder/encoder for the external VBTD SPP FIFO record contract.
 * This module does not register ListenSPP or perform FIFO/D-Bus I/O.
 */
#ifndef AA_VBTD_SPP_FIFO_H
#define AA_VBTD_SPP_FIFO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_VBTD_SPP_RX_HEADER_LEN 8u
#define AA_VBTD_SPP_MAX_PAYLOAD 1024u
#define AA_VBTD_SPP_TX_FRAME_SIZE (4u + AA_VBTD_SPP_MAX_PAYLOAD)
#define AA_VBTD_SPP_EVENT_DATA 3u
#define AA_VBTD_SPP_EVENT_OPEN 0x00f0u
#define AA_VBTD_SPP_EVENT_TX_RESULT 0x00f1u
#define AA_VBTD_SPP_EVENT_TX_THREAD 0x00f2u

typedef enum {
    AA_VBTD_SPP_OK = 0,
    AA_VBTD_SPP_ERR_ARGUMENT = -1,
    AA_VBTD_SPP_ERR_LENGTH = -2,
    AA_VBTD_SPP_ERR_CALLBACK = -3
} aa_vbtd_spp_status;

typedef struct {
    uint8_t bytes[AA_VBTD_SPP_RX_HEADER_LEN + AA_VBTD_SPP_MAX_PAYLOAD];
    size_t used;
    size_t expected;
    uint32_t records;
    uint32_t errors;
} aa_vbtd_spp_fifo;

/* The callback receives one complete record. payload is valid only until the
 * callback returns; it must consume or copy it synchronously. A nonzero
 * return rejects this record, but subsequent records are still delivered. */
typedef int (*aa_vbtd_spp_record_fn)(void *context, uint16_t event,
                                     uint16_t arg, uint16_t channel,
                                     const uint8_t *payload, size_t payload_len);

void aa_vbtd_spp_fifo_reset(aa_vbtd_spp_fifo *fifo);

/* Feed arbitrary partial/multiple RX records. Partial records are retained.
 * RX layout: LE16 event, LE16 payload length, LE16 arg, LE16 channel, payload. */
aa_vbtd_spp_status aa_vbtd_spp_fifo_feed(aa_vbtd_spp_fifo *fifo,
                                         const uint8_t *data, size_t len,
                                         aa_vbtd_spp_record_fn callback,
                                         void *context, size_t *records_out);

/* Encode the vendor TX thread's fixed-size record: LE16 channel, LE16 length,
 * payload (1..1024 bytes), then zero padding to exactly 1028 bytes. */
aa_vbtd_spp_status aa_vbtd_spp_fifo_encode_tx(uint16_t channel,
                                              const uint8_t *payload,
                                              size_t payload_len,
                                              uint8_t out[AA_VBTD_SPP_TX_FRAME_SIZE]);

#ifdef __cplusplus
}
#endif
#endif /* AA_VBTD_SPP_FIFO_H */
