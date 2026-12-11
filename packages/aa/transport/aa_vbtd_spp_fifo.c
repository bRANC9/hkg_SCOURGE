/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "aa_vbtd_spp_fifo.h"

#include <stdbool.h>
#include <string.h>

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void write_le16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value & 0xffu);
    p[1] = (uint8_t)(value >> 8);
}

void aa_vbtd_spp_fifo_reset(aa_vbtd_spp_fifo *fifo)
{
    if (fifo != NULL)
        memset(fifo, 0, sizeof *fifo);
}

aa_vbtd_spp_status aa_vbtd_spp_fifo_feed(aa_vbtd_spp_fifo *fifo,
                                         const uint8_t *data, size_t len,
                                         aa_vbtd_spp_record_fn callback,
                                         void *context, size_t *records_out)
{
    if (fifo == NULL || (data == NULL && len != 0u) || callback == NULL ||
        records_out == NULL)
        return AA_VBTD_SPP_ERR_ARGUMENT;
    *records_out = 0u;

    size_t offset = 0u;
    aa_vbtd_spp_status status = AA_VBTD_SPP_OK;
    for (;;) {
        if (fifo->used == AA_VBTD_SPP_RX_HEADER_LEN && fifo->expected == 0u) {
            const size_t payload_len = read_le16(fifo->bytes + 2u);
            if (payload_len > AA_VBTD_SPP_MAX_PAYLOAD) {
                fifo->errors++;
                fifo->used = 0u;
                return AA_VBTD_SPP_ERR_LENGTH;
            }
            fifo->expected = AA_VBTD_SPP_RX_HEADER_LEN + payload_len;
        }

        if (fifo->expected != 0u && fifo->used == fifo->expected) {
            const uint16_t event = read_le16(fifo->bytes);
            const uint16_t arg = read_le16(fifo->bytes + 4u);
            const uint16_t channel = read_le16(fifo->bytes + 6u);
            const size_t payload_len = fifo->expected - AA_VBTD_SPP_RX_HEADER_LEN;
            const uint8_t *payload = payload_len == 0u ? NULL :
                                     fifo->bytes + AA_VBTD_SPP_RX_HEADER_LEN;
            if (callback(context, event, arg, channel, payload, payload_len) != 0) {
                fifo->errors++;
                /* The record boundary is known; keep consuming this read. */
                status = AA_VBTD_SPP_ERR_CALLBACK;
            } else {
                fifo->records++;
                (*records_out)++;
            }
            fifo->used = 0u;
            fifo->expected = 0u;
            continue;
        }

        if (offset == len)
            break;
        const size_t target = fifo->expected != 0u ? fifo->expected :
                              AA_VBTD_SPP_RX_HEADER_LEN;
        const size_t needed = target - fifo->used;
        const size_t available = len - offset;
        const size_t take = needed < available ? needed : available;
        if (take == 0u || fifo->used + take > sizeof fifo->bytes) {
            fifo->errors++;
            fifo->used = 0u;
            fifo->expected = 0u;
            return AA_VBTD_SPP_ERR_LENGTH;
        }
        memcpy(fifo->bytes + fifo->used, data + offset, take);
        fifo->used += take;
        offset += take;
    }
    return status;
}

aa_vbtd_spp_status aa_vbtd_spp_fifo_encode_tx(uint16_t channel,
                                              const uint8_t *payload,
                                              size_t payload_len,
                                              uint8_t out[AA_VBTD_SPP_TX_FRAME_SIZE])
{
    if (out == NULL || (payload == NULL && payload_len != 0u))
        return AA_VBTD_SPP_ERR_ARGUMENT;
    if (payload_len == 0u || payload_len > AA_VBTD_SPP_MAX_PAYLOAD)
        return AA_VBTD_SPP_ERR_LENGTH;
    memset(out, 0, AA_VBTD_SPP_TX_FRAME_SIZE);
    write_le16(out, channel);
    write_le16(out + 2u, (uint16_t)payload_len);
    if (payload_len != 0u)
        memcpy(out + 4u, payload, payload_len);
    return AA_VBTD_SPP_OK;
}
